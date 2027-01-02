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



// some configuring defines that specify the capabilities of this architecture
// or aspects of the recompiling

// protect FC_ADDR over function calls if necessary
// #define DRC_PROTECT_ADDR_REG

// try to use non-flags generating functions if possible
#define DRC_FLAGS_INVALIDATION
// try to replace _simple functions by code
#define DRC_FLAGS_INVALIDATION_DCODE

// type with the same size as a pointer
#define DRC_PTR_SIZE_IM uint64_t

// calling convention modifier
#define DRC_CALL_CONV	/* nothing */
#define DRC_FC			/* nothing */


// register mapping
typedef uint8_t HostReg;

#define HOST_EAX 0
#define HOST_ECX 1
#define HOST_EDX 2
#define HOST_EBX 3
#define HOST_ESI 6
#define HOST_EDI 7


// register that holds function return values
#define FC_RETOP HOST_EAX

// register used for address calculations, if the ABI does not
// state that this register is preserved across function calls
// then define DRC_PROTECT_ADDR_REG above
#define FC_ADDR HOST_EBX

#if defined (_WIN64)
#define FC_OP1 HOST_ECX
#define FC_OP2 HOST_EDX
#else
// register that holds the first parameter
#define FC_OP1 HOST_EDI

// register that holds the second parameter
#define FC_OP2 HOST_ESI
#endif

// special register that holds the third parameter for _R3 calls (byte accessible)
#define FC_OP3 HOST_EAX

// register that holds byte-accessible temporary values
#define FC_TMP_BA1 HOST_ECX

// register that holds byte-accessible temporary values
#define FC_TMP_BA2 HOST_EDX


// temporary register for LEA
#define TEMP_REG_DRC HOST_ESI


// move a full register from reg_src to reg_dst
static void gen_mov_regs(HostReg reg_dst,HostReg reg_src) {
	if (reg_dst==reg_src) return;
	cache_addb(0x8b);					// mov reg_dst,reg_src
	cache_addb(0xc0+(reg_dst<<3)+reg_src);
}

static void gen_mov_reg_qword(HostReg dest_reg,uint64_t imm);

// This function generates an instruction with register addressing and a memory location
static INLINE void gen_reg_memaddr(HostReg reg,void* data,uint8_t op,uint8_t prefix=0) {
	int64_t diff = (int64_t)data-((int64_t)cache_rwtox(cache.pos+(prefix?7:6)));
//	if ((diff<0x80000000LL) && (diff>-0x80000000LL)) { //clang messes itself up on this...
	if ( (diff>>63) == (diff>>31) ) { //signed bit extend, test to see if value fits in an int32_t
		// mov reg,[rip+diff] (or similar, depending on the op) to fetch *data
		if(prefix) cache_addb(prefix);
		cache_addb(op);
		cache_addb(0x05+(reg<<3));
		// RIP-relative addressing is offset after the instruction 
		cache_addd((uint32_t)(((uint64_t)diff)&0xffffffffLL)); 
	} else if ((uint64_t)data<0x100000000LL) {
		// mov reg,[data] (or similar, depending on the op) when absolute address of data is <4GB
		if(prefix) cache_addb(prefix);
		cache_addb(op);
		cache_addw(0x2504+(reg<<3));
		cache_addd((uint32_t)(((uint64_t)data)&0xffffffffLL));
	} else {
		// load 64-bit data into tmp_reg and do mov reg,[tmp_reg] (or similar, depending on the op)
		HostReg tmp_reg = HOST_EAX;
		if(reg == HOST_EAX) tmp_reg = HOST_ECX;

		cache_addb(0x50+tmp_reg);	// push rax/rcx
		gen_mov_reg_qword(tmp_reg,(uint64_t)data);

		if(prefix) cache_addb(prefix);
		cache_addb(op);
		cache_addb(tmp_reg+(reg<<3));

		cache_addb(0x58+tmp_reg);	// pop rax/rcx
	}
}

// Same as above, but with immediate addressing and a memory location
static INLINE void gen_memaddr(uint8_t modreg,void* data,Bitu off,Bitu imm,uint8_t op,uint8_t prefix=0) {
	int64_t diff = (int64_t)data-((int64_t)cache_rwtox(cache.pos)+off+(prefix?7:6));
//	if ((diff<0x80000000LL) && (diff>-0x80000000LL)) {
	if ( (diff>>63) == (diff>>31) ) {
		// RIP-relative addressing is offset after the instruction 
		if(prefix) cache_addb(prefix);
		cache_addw(op+((modreg+1)<<8));
		cache_addd((uint32_t)(((uint64_t)diff)&0xffffffffLL));

		switch(off) {
			case 1: cache_addb(((uint8_t)imm&0xff)); break;
			case 2: cache_addw(((uint16_t)imm&0xffff)); break;
			case 4: cache_addd(((uint32_t)imm&0xffffffff)); break;
		}

	} else if ((uint64_t)data<0x100000000LL) {
		if(prefix) cache_addb(prefix);
		cache_addw(op+(modreg<<8));
		cache_addb(0x25);
		cache_addd((uint32_t)(((uint64_t)data)&0xffffffffLL));

		switch(off) {
			case 1: cache_addb(((uint8_t)imm&0xff)); break;
			case 2: cache_addw(((uint16_t)imm&0xffff)); break;
			case 4: cache_addd(((uint32_t)imm&0xffffffff)); break;
		}

	} else {
		HostReg tmp_reg = HOST_EAX;

		cache_addb(0x50+tmp_reg);	// push rax
		gen_mov_reg_qword(tmp_reg,(uint64_t)data);

		if(prefix) cache_addb(prefix);
		cache_addw(op+((modreg-4+tmp_reg)<<8));

		switch(off) {
			case 1: cache_addb(((uint8_t)imm&0xff)); break;
			case 2: cache_addw(((uint16_t)imm&0xffff)); break;
			case 4: cache_addd(((uint32_t)imm&0xffffffff)); break;
		}

		cache_addb(0x58+tmp_reg);	// pop rax
	}
}

// move a 32bit (dword==true) or 16bit (dword==false) value from memory into dest_reg
// 16bit moves may destroy the upper 16bit of the destination register
static void gen_mov_word_to_reg(HostReg dest_reg,void* data,bool dword,uint8_t prefix=0) {
	if (!dword) gen_reg_memaddr(dest_reg,data,0xb7,0x0f);	// movzx reg,[data] - zero extend data, fixes LLVM compile where the called function does not extend the parameters
	else gen_reg_memaddr(dest_reg,data,0x8b,prefix);	// mov reg,[data]
} 

// move a 16bit constant value into dest_reg
// the upper 16bit of the destination register may be destroyed
static void gen_mov_word_to_reg_imm(HostReg dest_reg,uint16_t imm) {
	cache_addb(0xb8+dest_reg);			// mov reg,imm
	cache_addd((uint32_t)imm);
}

// move a 32bit constant value into dest_reg
static void gen_mov_dword_to_reg_imm(HostReg dest_reg,uint32_t imm) {
	cache_addb(0xb8+dest_reg);			// mov reg,imm
	cache_addd(imm);
}

// move a 64bit constant value into a full register
static void gen_mov_reg_qword(HostReg dest_reg,uint64_t imm) {
	if (imm==(uint32_t)imm) {
		gen_mov_dword_to_reg_imm(dest_reg, (uint32_t)imm);
		return;
	}
	cache_addb(0x48);
	cache_addb(0xb8+dest_reg);			// mov dest_reg,imm
	cache_addq(imm);
}

// move 32bit (dword==true) or 16bit (dword==false) of a register into memory
static void gen_mov_word_from_reg(HostReg src_reg,void* dest,bool dword,uint8_t prefix=0) {
	gen_reg_memaddr(src_reg,dest,0x89,(dword?prefix:0x66));		// mov [data],reg
}

// move an 8bit value from memory into dest_reg
// the upper 24bit of the destination register can be destroyed
// this function does not use FC_OP1/FC_OP2 as dest_reg as these
// registers might not be directly byte-accessible on some architectures
static void gen_mov_byte_to_reg_low(HostReg dest_reg,void* data) {
	gen_reg_memaddr(dest_reg,data,0xb6,0x0f);	// movzx reg,[data]
}

// move an 8bit value from memory into dest_reg
// the upper 24bit of the destination register can be destroyed
// this function can use FC_OP1/FC_OP2 as dest_reg which are
// not directly byte-accessible on some architectures
static void gen_mov_byte_to_reg_low_canuseword(HostReg dest_reg,void* data) {
	gen_reg_memaddr(dest_reg,data,0xb6,0x0f);	// movzx reg,[data]
}

// move an 8bit constant value into dest_reg
// the upper 24bit of the destination register can be destroyed
// this function does not use FC_OP1/FC_OP2 as dest_reg as these
// registers might not be directly byte-accessible on some architectures
static void gen_mov_byte_to_reg_low_imm(HostReg dest_reg,uint8_t imm) {
	cache_addb(0xb8+dest_reg);			// mov reg,imm
	cache_addd((uint32_t)imm);
}

// move an 8bit constant value into dest_reg
// the upper 24bit of the destination register can be destroyed
// this function can use FC_OP1/FC_OP2 as dest_reg which are
// not directly byte-accessible on some architectures
static void gen_mov_byte_to_reg_low_imm_canuseword(HostReg dest_reg,uint8_t imm) {
	cache_addb(0xb8+dest_reg);			// mov reg,imm
	cache_addd((uint32_t)imm);
}

// move the lowest 8bit of a register into memory
static void gen_mov_byte_from_reg_low(HostReg src_reg,void* dest) {
	gen_reg_memaddr(src_reg,dest,0x88);	// mov byte [data],reg
}



// convert an 8bit word to a 32bit dword
// the register is zero-extended (sign==false) or sign-extended (sign==true)
static void gen_extend_byte(bool sign,HostReg reg) {
	cache_addw(0xb60f+(sign?0x800:0));		// movsx/movzx
	cache_addb(0xc0+(reg<<3)+reg);
}

// convert a 16bit word to a 32bit dword
// the register is zero-extended (sign==false) or sign-extended (sign==true)
static void gen_extend_word(bool sign,HostReg reg) {
	cache_addw(0xb70f+(sign?0x800:0));		// movsx/movzx
	cache_addb(0xc0+(reg<<3)+reg);
}



#define DRC_HAS_SELECT
// dest_reg=src_reg if cond_reg is not zero (all 32bit)
static void gen_mov_if_nonzero(HostReg dest_reg,HostReg src_reg,HostReg cond_reg) {
	cache_addb(0x85);						// test cond_reg,cond_reg
	cache_addb(0xc0+(cond_reg<<3)+cond_reg);
	cache_addw(0x450f);						// cmovnz dest_reg,src_reg
	cache_addb(0xc0+(dest_reg<<3)+src_reg);
}

#define DRC_HAS_BSWAP
// swap the bytes of a 32bit register
static void gen_bswap(HostReg reg) {
	cache_addb(0x0f);						// bswap reg
	cache_addb(0xc8+reg);
}

// add a 32bit value from memory to a full register
static void gen_add(HostReg reg,void* op) {
	gen_reg_memaddr(reg,op,0x03);		// add reg,[data]
}

// add a 32bit constant value to a full register
static void gen_add_imm(HostReg reg,uint32_t imm) {
	if (!imm) return;
	cache_addw(0xc081+(reg<<8));		// add reg,imm
	cache_addd(imm);
}

// and a 32bit constant value with a full register
static void gen_and_imm(HostReg reg,uint32_t imm) {
	cache_addw(0xe081+(reg<<8));		// and reg,imm
	cache_addd(imm);
}

// shift right a register by an 8-bit constant
static void gen_shr_imm(HostReg reg,uint8_t imm) {
	cache_addw(0xe8c1+(reg<<8));		// shr reg,imm
	cache_addb(imm);
}


// move a 32bit constant value into memory
static void gen_mov_direct_dword(void* dest,uint32_t imm) {
	gen_memaddr(0x4,dest,4,imm,0xc7);	// mov [data],imm
}


// move an address into memory
static void INLINE gen_mov_direct_ptr(void* dest,DRC_PTR_SIZE_IM imm) {
	gen_mov_reg_qword(HOST_EAX,imm);
	gen_mov_word_from_reg(HOST_EAX,dest,true,0x48);		// 0x48 prefixes full 64-bit mov
}

// the same, all registers keep their values
static void INLINE gen_mov_direct_ptr_keep(void* dest,DRC_PTR_SIZE_IM imm) {
	gen_mov_direct_dword(dest,(uint32_t)imm);
	gen_mov_direct_dword((uint8_t*)dest+4,(uint32_t)(imm>>32u));
}


// add an 8bit constant value to a memory value
static void gen_add_direct_byte(void* dest,int8_t imm) {
	if (!imm) return;
	gen_memaddr(0x4,dest,1,imm,0x83);	// add [data],imm
}

// add a 32bit (dword==true) or 16bit (dword==false) constant value to a memory value
static void gen_add_direct_word(void* dest,uint32_t imm,bool dword) {
	if (!imm) return;
	if ((imm<128) && dword) {
		gen_add_direct_byte(dest,(int8_t)imm);
		return;
	}
	gen_memaddr(0x4,dest,(dword?4:2),imm,0x81,(dword?0:0x66));	// add [data],imm
}

// subtract an 8bit constant value from a memory value
static void gen_sub_direct_byte(void* dest,int8_t imm) {
	if (!imm) return;
	gen_memaddr(0x2c,dest,1,imm,0x83);
}

// subtract a 32bit (dword==true) or 16bit (dword==false) constant value from a memory value
static void gen_sub_direct_word(void* dest,uint32_t imm,bool dword) {
	if (!imm) return;
	if ((imm<128) && dword) {
		gen_sub_direct_byte(dest,(int8_t)imm);
		return;
	}
	gen_memaddr(0x2c,dest,(dword?4:2),imm,0x81,(dword?0:0x66));	// sub [data],imm
}



// effective address calculation, destination is dest_reg
// scale_reg is scaled by scale (scale_reg*(2^scale)) and
// added to dest_reg, then the immediate value is added
static INLINE void gen_lea(HostReg dest_reg,HostReg scale_reg,Bitu scale,Bits imm) {
	uint8_t rm_base;
	Bitu imm_size;
	if (!imm) {
		imm_size=0;	rm_base=0x0;			//no imm
	} else if ((imm>=-128 && imm<=127)) {
		imm_size=1;	rm_base=0x40;			//Signed byte imm
	} else {
		imm_size=4;	rm_base=0x80;			//Signed dword imm
	}

	// ea_reg := ea_reg+scale_reg*(2^scale)+imm
	cache_addb(0x48);
	cache_addb(0x8d);			//LEA
	cache_addb(0x04+(dest_reg << 3)+rm_base);	//The sib indicator
	cache_addb((uint8_t)(dest_reg+(scale_reg<<3)+(scale<<6)));

	switch (imm_size) {
	case 0:	break;
	case 1:cache_addb((uint8_t)imm);break;
	case 4:cache_addd((uint32_t)imm);break;
	}
}

// effective address calculation, destination is dest_reg
// dest_reg is scaled by scale (dest_reg*(2^scale)),
// then the immediate value is added
static INLINE void gen_lea(HostReg dest_reg,Bitu scale,Bits imm) {
	// ea_reg := ea_reg*(2^scale)+imm
	// ea_reg :=   op2 *(2^scale)+imm
	cache_addb(0x48);
	cache_addb(0x8d);			//LEA
	cache_addb(0x04+(dest_reg<<3));
	cache_addb((uint8_t)(0x05+(dest_reg<<3)+(scale<<6)));

	cache_addd((uint32_t)imm);		// always add dword immediate
}



// rel32 of a "call rel32" at xpos (where it runs) to func, if func is in reach. It is when
// the code cache is near DOSBox-X's code (cache_mmap_hint).
static bool gen_call_rel32(const uint8_t* xpos,const void* func,uint32_t &rel) {
	const int64_t diff=(int64_t)(uintptr_t)func-((int64_t)(uintptr_t)xpos+5);
	if ((diff>>63)!=(diff>>31)) return false;
	rel=(uint32_t)diff;
	return true;
}

// Every call is 12 bytes at pos in the cache: call rel32 and a 7 byte nop when func is in
// reach, else mov rax,func; call rax. gen_fill_function_ptr rewrites the 12 bytes of calls
// recorded by InvalidateFlags (cache.pos before gen_call_function_raw or
// gen_call_function_setup) with another call or with inline code.
static void gen_call_patchable_write(uint8_t* pos,const void* func) {
	uint32_t rel;
	if (gen_call_rel32((const uint8_t*)cache_rwtox(pos),func,rel)) {
		pos[0]=0xe8;
		*(uint32_t*)(pos+1)=rel;
		pos[5]=0x0f; pos[6]=0x1f; pos[7]=0x80;		// nop dword [rax+0]
		*(uint32_t*)(pos+8)=0;
	} else {
		*(uint16_t*)(pos+0)=0xb848;
		*(uint64_t*)(pos+2)=(uint64_t)(uintptr_t)func;
		*(uint16_t*)(pos+10)=0xd0ff;
	}
}

// generate a call to a parameterless function
template <typename T> static void INLINE gen_call_function_raw(const T func) {
	gen_call_patchable_write(cache.pos,(const void*)func);
	cache.pos+=12;
}

// generate a call to a function with paramcount parameters
// note: the parameters are loaded in the architecture specific way
// using the gen_load_param_ functions below
template <typename T> static uint64_t INLINE gen_call_function_setup(const T func,Bitu paramcount,bool fastcall=false) {
	(void)paramcount;
	(void)fastcall;

	uint64_t proc_addr = (uint64_t)cache.pos;
	gen_call_patchable_write(cache.pos,(const void*)func);
	cache.pos+=12;
	return proc_addr;
}


// load an immediate value as param'th function parameter
static void INLINE gen_load_param_imm(Bitu imm,Bitu param) {
	// move an immediate 32bit value into a 64bit param reg
	switch (param) {
		case 0:			// mov param1,imm32
			gen_mov_dword_to_reg_imm(FC_OP1,(uint32_t)imm);
			break;
		case 1:			// mov param2,imm32
			gen_mov_dword_to_reg_imm(FC_OP2,(uint32_t)imm);
			break;
#if defined (_WIN64)
		case 2:			// mov r8d,imm32
			cache_addw(0xb841);
			cache_addd((uint32_t)imm);
			break;
		case 3:			// mov r9d,imm32
			cache_addw(0xb941);
			cache_addd((uint32_t)imm);
			break;
#else
		case 2:			// mov rdx,imm32
			gen_mov_dword_to_reg_imm(HOST_EDX,(uint32_t)imm);
			break;
		case 3:			// mov rcx,imm32
			gen_mov_dword_to_reg_imm(HOST_ECX,(uint32_t)imm);
			break;
#endif
		default:
			E_Exit("I(mm) >4 params unsupported");
			break;
	}
}

// load an address as param'th function parameter
static void INLINE gen_load_param_addr(DRC_PTR_SIZE_IM addr,Bitu param) {
	// move an immediate 64bit value into a 64bit param reg
	switch (param) {
		case 0:			// mov param1,addr64
			gen_mov_reg_qword(FC_OP1,addr);
			break;
		case 1:			// mov param2,addr64
			gen_mov_reg_qword(FC_OP2,addr);
			break;
#if defined (_WIN64)
		case 2:			// mov r8,addr64
			cache_addw(0xb849);
			cache_addq(addr);
			break;
		case 3:			// mov r9,addr64
			cache_addw(0xb949);
			cache_addq(addr);
			break;
#else
		case 2:			// mov rdx,addr64
			gen_mov_reg_qword(HOST_EDX,addr);
			break;
		case 3:			// mov rcx,addr64
			gen_mov_reg_qword(HOST_ECX,addr);
			break;
#endif
		default:
			E_Exit("A(ddr) >4 params unsupported");
			break;
	}
}

// load a host-register as param'th function parameter
static void INLINE gen_load_param_reg(Bitu reg,Bitu param) {
	// move a register into a 64bit param reg, {inputregs}!={outputregs}
	switch (param) {
		case 0:		// mov param1,reg&7
			gen_mov_regs(FC_OP1,reg&7);
			break;
		case 1:		// mov param2,reg&7
			gen_mov_regs(FC_OP2,reg&7);
			break;
#if defined (_WIN64)
		case 2:		// mov r8,reg&7
			cache_addw(0x8949);
			cache_addb(0xc0 + ((reg & 7) << 3));
			break;
		case 3:		// mov r9,reg&7
			cache_addw(0x8949);
			cache_addb(0xc1 + ((reg & 7) << 3));
			break;
#else
		case 2:		// mov rdx,reg&7
			gen_mov_regs(HOST_EDX,reg&7);
			break;
		case 3:		// mov rcx,reg&7
			gen_mov_regs(HOST_ECX,reg&7);
			break;
#endif
		default:
			E_Exit("R(eg) >4 params unsupported");
			break;
	}
}

// load a value from memory as param'th function parameter
static void INLINE gen_load_param_mem(Bitu mem,Bitu param) {
	// move memory content into a 64bit param reg
	switch (param) {
		case 0:		// mov param1,[mem]
			gen_mov_word_to_reg(FC_OP1,(void*)mem,true);
			break;
		case 1:		// mov param2,[mem]
			gen_mov_word_to_reg(FC_OP2,(void*)mem,true);
			break;
#if defined (_WIN64)
		case 2:		// mov r8d,[mem]
			gen_mov_word_to_reg(0,(void*)mem,true,0x44);	// 0x44, use x64 rXd regs
			break;
		case 3:		// mov r9d,[mem]
			gen_mov_word_to_reg(1,(void*)mem,true,0x44);	// 0x44, use x64 rXd regs
			break;
#else
		case 2:		// mov edx,[mem]
			gen_mov_word_to_reg(HOST_EDX,(void*)mem,true);
			break;
		case 3:		// mov ecx,[mem]
			gen_mov_word_to_reg(HOST_ECX,(void*)mem,true);
			break;
#endif
		default:
			E_Exit("R(eg) >4 params unsupported");
			break;
	}
}



// jump to an address pointed at by ptr, offset is in imm
static void gen_jmp_ptr(void * ptr,Bits imm=0) {
	cache_addw(0xa148);		// mov rax,[data]
	cache_addq((uint64_t)ptr);

	cache_addb(0xff);		// jmp [rax+imm]
	if (!imm) {
		cache_addb(0x20);
    } else if ((imm>=-128 && imm<=127)) {
		cache_addb(0x60);
		cache_addb((uint8_t)imm);
	} else {
		cache_addb(0xa0);
		cache_addd((uint32_t)imm);
	}
}


// short conditional jump (+-127 bytes) if register is zero
// the destination is set by gen_fill_branch() later
static uint64_t gen_create_branch_on_zero(HostReg reg,bool dword) {
	if (!dword) cache_addb(0x66);
	cache_addb(0x0b);					// or reg,reg
	cache_addb(0xc0+reg+(reg<<3));

	cache_addw(0x0074);					// jz addr
	return ((uint64_t)cache.pos-1);
}

// short conditional jump (+-127 bytes) if register is nonzero
// the destination is set by gen_fill_branch() later
static uint64_t gen_create_branch_on_nonzero(HostReg reg,bool dword) {
	if (!dword) cache_addb(0x66);
	cache_addb(0x0b);					// or reg,reg
	cache_addb(0xc0+reg+(reg<<3));

	cache_addw(0x0075);					// jnz addr
	return ((uint64_t)cache.pos-1);
}

// calculate relative offset and fill it into the location pointed to by data
static void gen_fill_branch(DRC_PTR_SIZE_IM data) {
#if C_DEBUG
	int64_t len=(uint64_t)cache.pos-data;
	if (len<0) len=-len;
	if (len>126) LOG_MSG("Big jump %d",(int)len);
#endif
	*(uint8_t*)data=(uint8_t)((uint64_t)cache.pos-data-1);
}

// conditional jump if register is nonzero
// for isdword==true the 32bit of the register are tested
// for isdword==false the lowest 8bit of the register are tested
static uint64_t gen_create_branch_long_nonzero(HostReg reg,bool isdword) {
	// isdword: cmp reg32,0
	// not isdword: cmp reg8,0
	cache_addb(0x0a+(isdword?1:0));				// or reg,reg
	cache_addb(0xc0+reg+(reg<<3));

	cache_addw(0x850f);		// jnz
	cache_addd(0);
	return ((uint64_t)cache.pos-4);
}

// this backend supports translating code that can be restarted after a guest
// page fault raised inside a helper (see dyn_pf_safe_call in decoder_basic.h)
#define DRC_PAGING_SAFE

// conditional jump if the byte at flag is nonzero; all registers keep their values
// the destination is set by gen_fill_branch_long() later
static uint64_t gen_create_branch_long_on_byte_nonzero(void* flag) {
	gen_memaddr(0x3c,flag,1,0,0x80);	// cmp byte [flag],0
	cache_addw(0x850f);			// jnz
	cache_addd(0);
	return ((uint64_t)cache.pos-4);
}

// compare 32bit-register against zero and jump if value less/equal than zero
static uint64_t gen_create_branch_long_leqzero(HostReg reg) {
	cache_addw(0xf883+(reg<<8));
	cache_addb(0x00);		// cmp reg,0

	cache_addw(0x8e0f);		// jle
	cache_addd(0);
	return ((uint64_t)cache.pos-4);
}

// calculate long relative offset and fill it into the location pointed to by data
static void gen_fill_branch_long(uint64_t data) {
	*(uint32_t*)data=(uint32_t)((uint64_t)cache.pos-data-4);
}

static void gen_run_code(void) {
	cache_addw(0x5355);     // push rbp,rbx
	cache_addb(0x56);       // push rsi
	cache_addd(0x20EC8348); // sub rsp, 32
	cache_addb(0x48);cache_addw(0x2D8D);cache_addd(2); // lea rbp, [rip+2]
	cache_addw(0xE0FF+(FC_OP1<<8)); // jmp FC_OP1
	cache_addd(0x20C48348); // add rsp, 32
	cache_addd(0xC35D5B5E); // pop rsi,rbx,rbp;ret
}

// return from a function
static void gen_return_function(void) {
	cache_addw(0xE5FF); // jmp rbp
}

#ifdef DRC_FLAGS_INVALIDATION
// called when a call to a function can be replaced by a
// call to a simpler function
// check gen_call_function_raw and gen_call_function_setup
// for the targeted code
static void gen_fill_function_ptr(uint8_t * pos,void* fct_ptr,Bitu flags_type) {
#ifdef DRC_FLAGS_INVALIDATION_DCODE
	// try to avoid function calls but rather directly fill in code
	switch (flags_type) {
		case t_ADDb:
		case t_ADDw:
		case t_ADDd:
			// mov eax,FC_OP1; add eax,FC_OP2
			*(uint32_t*)(pos+0)=0xc001c089+(FC_OP1<<11)+(FC_OP2<<27);
			*(uint32_t*)(pos+4)=0x909006eb;	// skip
			*(uint32_t*)(pos+8)=0x90909090;
			return;
		case t_ORb:
		case t_ORw:
		case t_ORd:
			// mov eax,FC_OP1; or eax,FC_OP2
			*(uint32_t*)(pos+0)=0xc009c089+(FC_OP1<<11)+(FC_OP2<<27);
			*(uint32_t*)(pos+4)=0x909006eb;	// skip
			*(uint32_t*)(pos+8)=0x90909090;
			return;
		case t_ANDb:
		case t_ANDw:
		case t_ANDd:
			// mov eax,FC_OP1; and eax,FC_OP2
			*(uint32_t*)(pos+0)=0xc021c089+(FC_OP1<<11)+(FC_OP2<<27);
			*(uint32_t*)(pos+4)=0x909006eb;	// skip
			*(uint32_t*)(pos+8)=0x90909090;
			return;
		case t_SUBb:
		case t_SUBw:
		case t_SUBd:
			// mov eax,FC_OP1; sub eax,FC_OP2
			*(uint32_t*)(pos+0)=0xc029c089+(FC_OP1<<11)+(FC_OP2<<27);
			*(uint32_t*)(pos+4)=0x909006eb;	// skip
			*(uint32_t*)(pos+8)=0x90909090;
			return;
		case t_XORb:
		case t_XORw:
		case t_XORd:
			// mov eax,FC_OP1; xor eax,FC_OP2
			*(uint32_t*)(pos+0)=0xc031c089+(FC_OP1<<11)+(FC_OP2<<27);
			*(uint32_t*)(pos+4)=0x909006eb;	// skip
			*(uint32_t*)(pos+8)=0x90909090;
			return;
		case t_CMPb:
		case t_CMPw:
		case t_CMPd:
		case t_TESTb:
		case t_TESTw:
		case t_TESTd:
			*(uint32_t*)(pos+0)=0x90900aeb;	// skip
			*(uint32_t*)(pos+4)=0x90909090;
			*(uint32_t*)(pos+8)=0x90909090;
			return;
		case t_INCb:
		case t_INCw:
		case t_INCd:
			*(uint32_t*)(pos+0)=0xc0ffc089+(FC_OP1<<11); // mov eax,ecx; inc eax
			*(uint32_t*)(pos+4)=0x909006eb;	// skip
			*(uint32_t*)(pos+8)=0x90909090;
				return;
		case t_DECb:
		case t_DECw:
		case t_DECd:
			*(uint32_t*)(pos+0)=0xc8ffc089+(FC_OP1<<11); // mov eax, FC_OP1; dec eax
			*(uint32_t*)(pos+4)=0x909006eb;	// skip
			*(uint32_t*)(pos+8)=0x90909090;
			return;
		case t_NEGb:
		case t_NEGw:
		case t_NEGd:
			*(uint32_t*)(pos+0)=0xd8f7c089+(FC_OP1<<11); // mov eax, FC_OP1; neg eax
			*(uint32_t*)(pos+4)=0x909006eb;	// skip
			*(uint32_t*)(pos+8)=0x90909090;
			return;
	}
#endif
	gen_call_patchable_write(pos,fct_ptr);		// call the other function
}
#endif

static void cache_block_closing(uint8_t* block_start,Bitu block_size) {
	(void)block_start;
	(void)block_size;
}

static void cache_block_before_close(void) { }


/* Inline fast path for guest memory accesses: the segment limit check of the *_seg_drc
 * helpers and the TLB lookup of the *_checked_drc helpers, done in the generated code.
 * Anything the fast compares cannot decide (a segment that needs the slow limit or type
 * check, an access past the limit or crossing a page, a page without a direct TLB
 * pointer) jumps to the slow path, the helper call the decoder emits right after
 * gen_mem_inline. Only r8-r11, volatile on both ABIs, and the destination register of a
 * read are changed, and the slow path's C call clobbers more than that. */
#define DRC_INLINE_MEM

#define DRC_IM_NOSEG	0xFFu

static void gen_im_rex(unsigned int reg,unsigned int index,unsigned int base) {
	const uint8_t rex=(uint8_t)(0x40u|((reg>>3u)<<2u)|((index>>3u)<<1u)|(base>>3u));
	if (rex!=0x40u) cache_addb(rex);
}

// op reg,[ptr] (imm_size 1: op [ptr],imm8), RIP-relative when in reach, else through r11;
// pfx is an operand size prefix (66h) or 0
static void gen_im_memop(uint8_t op,unsigned int reg,const void* ptr,unsigned int imm_size,uint8_t imm,uint8_t pfx=0) {
	const Bitu len=(pfx?1u:0u)+((reg>>3u)?1u:0u)+1u+1u+4u+imm_size;
	const int64_t diff=(int64_t)(uintptr_t)ptr-((int64_t)(uintptr_t)cache_rwtox(cache.pos)+(int64_t)len);
	if ((diff>>63)==(diff>>31)) {
		if (pfx) cache_addb(pfx);
		gen_im_rex(reg,0,0);
		cache_addb(op);
		cache_addb((uint8_t)(0x05u|((reg&7u)<<3u)));		// [rip+disp32]
		cache_addd((uint32_t)diff);
	} else {
		cache_addw(0xbb49);					// mov r11,imm64
		cache_addq((uint64_t)(uintptr_t)ptr);
		if (pfx) cache_addb(pfx);
		gen_im_rex(reg,0,11);
		cache_addb(op);
		cache_addb((uint8_t)(0x03u|((reg&7u)<<3u)));		// [r11]
	}
	if (imm_size==1) cache_addb(imm);
}

// reg (0-15) = ptr: lea reg,[rip+disp32] when in reach, else mov reg,imm64
static void gen_im_addr(unsigned int reg,const void* ptr) {
	const int64_t diff=(int64_t)(uintptr_t)ptr-((int64_t)(uintptr_t)cache_rwtox(cache.pos)+7);
	if ((diff>>63)==(diff>>31)) {
		cache_addb((uint8_t)(0x48u|((reg>>3u)<<2u)));		// REX.W (+R)
		cache_addb(0x8d);
		cache_addb((uint8_t)(0x05u|((reg&7u)<<3u)));		// [rip+disp32]
		cache_addd((uint32_t)diff);
	} else {
		cache_addb((uint8_t)(0x48u|(reg>>3u)));		// REX.W (+B)
		cache_addb((uint8_t)(0xb8u+(reg&7u)));			// mov reg,imm64
		cache_addq((uint64_t)(uintptr_t)ptr);
	}
}

/* ADD/SUB/CMP/AND/OR/XOR/TEST on dwords whose flags the next instruction (a Jcc) reads: the
 * lazy flags are set in the generated code instead of the dynrec_*_dword helper call, the same
 * stores (var1, var2, res, type). Operands in FC_OP1/FC_OP2, result in FC_RETOP. The flags
 * optimization never rewrites this code: it is not queued with a position (dyn_queue_ftype). */
#define DRC_INLINE_LAZYFLAGS

static void gen_lazyflags_dword(Bitu ftype) {
	uint8_t alu;						// the op's "r/m32,r32" opcode
	switch (ftype) {
		case t_ADDd: alu=0x01; break;
		case t_SUBd: case t_CMPd: alu=0x29; break;
		case t_ANDd: case t_TESTd: alu=0x21; break;
		case t_ORd: alu=0x09; break;
		case t_XORd: alu=0x31; break;
		default: E_Exit("gen_lazyflags_dword: type %d",(int)ftype);
	}
	gen_im_memop(0x89,FC_OP1,&lflags.var1,0,0);			// mov [var1],op1
	gen_im_memop(0x89,FC_OP2,&lflags.var2,0,0);			// mov [var2],op2
	cache_addb(0x89);cache_addb((uint8_t)(0xc0+(FC_OP1<<3)));	// mov eax,op1
	cache_addb(alu);cache_addb((uint8_t)(0xc0+(FC_OP2<<3)));	// add/sub/and/or/xor eax,op2
	gen_im_memop(0x89,0,&lflags.res,0,0);				// mov [res],eax
	const int64_t diff=(int64_t)(uintptr_t)&lflags.type-((int64_t)(uintptr_t)cache_rwtox(cache.pos)+11);
	if ((diff>>63)==(diff>>31)) {
		cache_addb(0x48);cache_addw(0x05c7);			// mov qword [rip+disp32],imm32
		cache_addd((uint32_t)diff);
	} else {
		cache_addw(0xbb49);					// mov r11,&lflags.type
		cache_addq((uint64_t)(uintptr_t)&lflags.type);
		cache_addb(0x49);cache_addw(0x03c7);			// mov qword [r11],imm32
	}
	cache_addd((uint32_t)ftype);
}

/* The Jcc (cc in BR_* order, the x86 condition code) right after gen_lazyflags_dword: lflags.type
 * is ftype for sure, so the op is redone on the host from the stored lazy flags and the
 * branch is taken on the host flags (the cycle update in between changed them). PF is the host
 * parity of the low result byte, as get_PF. Returns the rel8 of the taken branch, for
 * gen_fill_branch, as gen_create_branch_on_nonzero. */
static uint64_t gen_lazyflags_jcc(unsigned int cc,Bitu ftype) {
	switch (ftype) {
	case t_ADDd:
		gen_im_memop(0x8b,0,&lflags.var1,0,0);				// mov eax,[var1]
		gen_im_memop(0x03,0,&lflags.var2,0,0);				// add eax,[var2]
		break;
	case t_SUBd:
	case t_CMPd:
		gen_im_memop(0x8b,0,&lflags.var1,0,0);				// mov eax,[var1]
		gen_im_memop(0x3b,0,&lflags.var2,0,0);				// cmp eax,[var2]
		break;
	default:								// AND/OR/XOR/TEST
		gen_im_memop(0x8b,0,&lflags.res,0,0);				// mov eax,[res]
		cache_addw(0xc085);						// test eax,eax
		break;
	}
	cache_addb((uint8_t)(0x70+cc));cache_addb(0);				// jcc taken
	return (uint64_t)cache.pos-1;
}

struct DrcInlineMemFix {
	uint8_t* pos[8];
	unsigned int count = 0;
	bool wide = false;	// rel32 jumps: writes, whose code page check puts the slow path out of rel8 reach
};

static void gen_im_fill(uint8_t* pos);
static void gen_im_fill32(uint8_t* pos) {
	const uint32_t dist=(uint32_t)(cache.pos-pos-4);
	pos[0]=(uint8_t)dist;pos[1]=(uint8_t)(dist>>8u);pos[2]=(uint8_t)(dist>>16u);pos[3]=(uint8_t)(dist>>24u);
}

// jump to the slow path with condition code cc (rel8, or rel32 when fix.wide), filled by gen_im_fill_all
static void gen_im_jcc(DrcInlineMemFix& fix,uint8_t cc) {
	if (fix.wide) {
		cache_addb(0x0f);cache_addb((uint8_t)(0x80u+cc));
		cache_addd(0);
		fix.pos[fix.count++]=cache.pos-4;
	} else {
		cache_addb((uint8_t)(0x70u+cc));
		cache_addb(0);
		fix.pos[fix.count++]=cache.pos-1;
	}
}

static void gen_im_fill_all(DrcInlineMemFix& fix) {
	for (unsigned int i=0;i<fix.count;i++) {
		if (fix.wide) gen_im_fill32(fix.pos[i]);
		else gen_im_fill(fix.pos[i]);
	}
}

static void gen_im_fill(uint8_t* pos) {
	const Bitu dist=(Bitu)(cache.pos-pos-1);
	if (dist>127) E_Exit("dynrec inline memory access: jump of %u bytes",(unsigned int)dist);
	*pos=(uint8_t)dist;
}

/* A write to a page without a direct pointer (r9 the page number, r8 the linear address): when
 * the page is a dynrec code page (TLB write handler with the CodePageHandlerDynRec vtable) that
 * can take writes directly (fast_write) and no translated code covers the bytes written
 * (write_map), store into the page memory; else jump to the slow path, the handler call.
 * Uses r9-r11. */
static void gen_im_codepage_write(DrcInlineMemFix& fix,HostReg reg,unsigned int size) {
	drc_codepage_layout_init();
	gen_im_addr(10,&paging.tlb.writehandler[0]);		// mov r10,&paging.tlb.writehandler
	cache_addb(0x4f);cache_addb(0x8b);cache_addw(0xca14);		// mov r10,[r10+r9*8]
	cache_addw(0xbb49);cache_addq(drc_codepage_layout.vptr);	// mov r11,vptr
	cache_addb(0x4d);cache_addw(0x1a39);				// cmp [r10],r11
	gen_im_jcc(fix,0x5);						// jne slow: another handler
	cache_addb(0x4d);cache_addw(0x9a8b);				// mov r11,[r10+fast_write]
	cache_addd((uint32_t)drc_codepage_layout.fast_write);
	cache_addb(0x4d);cache_addw(0xdb85);				// test r11,r11
	gen_im_jcc(fix,0x4);						// jz slow
	cache_addb(0x45);cache_addw(0xc189);				// mov r9d,r8d
	cache_addw(0x8141);cache_addb(0xe1);cache_addd(0xfff);	// and r9d,0xfff
	if (size==2) cache_addb(0x66);
	cache_addb(0x43);						// cmp byte/word/dword [r10+r9+write_map],0
	cache_addb(size==1 ? 0x80 : 0x83);
	cache_addw(0x0abc);
	cache_addd((uint32_t)drc_codepage_layout.write_map);
	cache_addb(0x00);
	gen_im_jcc(fix,0x5);						// jne slow: translated code there
	if (size==2) cache_addb(0x66);
	cache_addb((uint8_t)(0x43u|((reg>>3u)<<2u)));
	cache_addb(size==1 ? 0x88 : 0x89);				// mov [r11+r9],reg8/16/32
	cache_addb((uint8_t)(0x04u|((reg&7u)<<3u)));
	cache_addb(0x0b);
}

/* The page and TLB part of the fast path: the size byte access at the linear address in r8d,
 * a read into reg (zero extended) or a write of reg; jumps to the slow path go into fix.
 * rmw (reads only): the page must also have a direct write pointer, so the write that follows
 * cannot fault (the read-modify-write reads, see dynrec_rmw_unwritable).
 * Changes r9 and r10, and r11 for writes (gen_im_codepage_write). */
static void gen_im_tlb_access(DrcInlineMemFix& fix,HostReg reg,unsigned int size,bool write,bool rmw=false) {
	if (size>1) {
		cache_addb(0x45);cache_addw(0xc189);			// mov r9d,r8d
		cache_addw(0x8141);cache_addb(0xe1);cache_addd(0xfff);	// and r9d,0xfff
		cache_addw(0x8141);cache_addb(0xf9);cache_addd(0x1000u-size);	// cmp r9d,0x1000-size
		gen_im_jcc(fix,0x7);					// ja slow: crosses the page
	}
	cache_addb(0x45);cache_addw(0xc189);				// mov r9d,r8d
	cache_addw(0xc141);cache_addb(0xe9);cache_addb(12);		// shr r9d,12
	if (rmw && !write) {
		gen_im_addr(10,&paging.tlb.write[0]);		// mov r10,&paging.tlb.write
		cache_addb(0x4f);cache_addb(0x8b);cache_addw(0xca14);	// mov r10,[r10+r9*8]
		cache_addb(0x4d);cache_addw(0xd285);			// test r10,r10
		gen_im_jcc(fix,0x4);					// jz slow: the write could fault
	}
	gen_im_addr(10,(write ? &paging.tlb.write[0] : &paging.tlb.read[0]));		// mov r10,&paging.tlb.read/write
	cache_addb(0x4f);cache_addb(0x8b);cache_addw(0xca14);		// mov r10,[r10+r9*8]
	cache_addb(0x4d);cache_addw(0xd285);				// test r10,r10
	uint8_t* direct=nullptr;
	uint8_t* stored=nullptr;
	if (write) {
		cache_addw(0x0075);					// jnz direct
		direct=cache.pos-1;
		gen_im_codepage_write(fix,reg,size);
		cache_addw(0x00eb);					// jmp over the direct access
		stored=cache.pos-1;
	} else {
		gen_im_jcc(fix,0x4);					// jz slow: no direct pointer
	}

	// the access at [r10+r8]
	if (direct) gen_im_fill(direct);
	if (write && size==2) cache_addb(0x66);
	cache_addb((uint8_t)(0x43u|((reg>>3u)<<2u)));
	if (write) cache_addb(size==1 ? 0x88 : 0x89);			// mov [r10+r8],reg8/16/32
	else if (size==1) cache_addw(0xb60f);				// movzx reg,byte [r10+r8]
	else if (size==2) cache_addw(0xb70f);				// movzx reg,word [r10+r8]
	else cache_addb(0x8b);						// mov reg,[r10+r8]
	cache_addb((uint8_t)(0x04u|((reg&7u)<<3u)));
	cache_addb(0x02);
	if (stored) gen_im_fill(stored);
}

/* Emit the fast path of a size byte access at the 32-bit linear address in addr: a read into
 * reg (zero extended like gen_mov_*_to_reg) or a write of reg. seg is the segment register to
 * check the limit of, or DRC_IM_NOSEG. Returns the jump over the slow path that follows, to
 * be filled with gen_im_fill after it. */
static uint8_t* gen_mem_inline(HostReg addr,HostReg reg,unsigned int size,bool write,unsigned int seg,bool rmw=false) {
	DrcInlineMemFix fix;
	fix.wide=write;

	cache_addb(0x41);					// mov r8d,addr
	cache_addb(0x89);
	cache_addb((uint8_t)(0xc0u+(addr<<3u)));

	if (seg!=DRC_IM_NOSEG) {
		gen_im_memop(0xf6,0,&Segs_check[seg].access,1,write?2:1);	// test byte [Segs_check.access],read 1 / write 2
		gen_im_jcc(fix,0x4);					// jz slow
		cache_addb(0x45);cache_addw(0xc189);			// mov r9d,r8d
		gen_im_memop(0x2b,9,&Segs_check[seg].base,0,0);	// sub r9d,[Segs_check.base]: the offset
		if (size>1) {
			cache_addw(0x8341);cache_addb(0xc1);cache_addb((uint8_t)(size-1));	// add r9d,size-1
			gen_im_jcc(fix,0x2);				// jc slow: past FFFFFFFFh
		}
		gen_im_memop(0x3b,9,&Segs_check[seg].limit,0,0);	// cmp r9d,[Segs_check.limit]
		gen_im_jcc(fix,0x7);					// ja slow
	}
	gen_im_tlb_access(fix,reg,size,write,rmw);

	cache_addw(0x00eb);						// jmp over the slow path
	uint8_t* done=cache.pos-1;
	gen_im_fill_all(fix);
	return done;
}


/* The check for a size byte write at the 32-bit linear address in addr (no segment check: done
 * before) that cannot fault or reach a handler: the bytes are in one page with a direct TLB write
 * pointer, the host address is then r10+r8. Jumps to the slow path go into fix. Uses r8-r10. */
static void gen_im_write_direct_check(DrcInlineMemFix& fix,HostReg addr,unsigned int size) {
	cache_addb(0x41);					// mov r8d,addr
	cache_addb(0x89);
	cache_addb((uint8_t)(0xc0u+(addr<<3u)));
	cache_addb(0x45);cache_addw(0xc189);			// mov r9d,r8d
	cache_addw(0x8141);cache_addb(0xe1);cache_addd(0xfff);	// and r9d,0xfff
	cache_addw(0x8141);cache_addb(0xf9);cache_addd(0x1000u-size);	// cmp r9d,0x1000-size
	gen_im_jcc(fix,0x7);					// ja slow: crosses the page
	cache_addb(0x45);cache_addw(0xc189);			// mov r9d,r8d
	cache_addw(0xc141);cache_addb(0xe9);cache_addb(12);	// shr r9d,12
	gen_im_addr(10,&paging.tlb.write[0]);		// mov r10,&paging.tlb.write
	cache_addb(0x4f);cache_addb(0x8b);cache_addw(0xca14);	// mov r10,[r10+r9*8]
	cache_addb(0x4d);cache_addw(0xd285);			// test r10,r10
	gen_im_jcc(fix,0x4);					// jz slow: no direct pointer
}

/* Copy the 8 or 10 bytes at src to the host address r10+r8 (after gen_im_write_direct_check).
 * Uses rax and r11. */
static void gen_im_copy_to_direct(const void* src,unsigned int size) {
	cache_addw(0xbb49);cache_addq((uint64_t)(uintptr_t)src);	// mov r11,src
	cache_addb(0x49);cache_addb(0x8b);cache_addb(0x03);	// mov rax,[r11]
	cache_addb(0x4b);cache_addb(0x89);cache_addw(0x0204);	// mov [r10+r8],rax
	if (size==10) {
		cache_addb(0x41);cache_addw(0xb70f);cache_addw(0x0843);	// movzx eax,word [r11+8]
		cache_addw(0x4366);cache_addb(0x89);cache_addb(0x44);cache_addw(0x0802);	// mov [r10+r8+8],ax
	}
}

/* An 8-byte read at the 32-bit linear address in addr (no segment check: done before) into the
 * 8 bytes at dst with one 64-bit load and one 64-bit store, when the bytes are in one page with
 * a direct TLB pointer; returns the jump over the slow path (a C call) that follows. Uses rax,
 * r8-r11. */
static uint8_t* gen_im_read_q(HostReg addr,void* dst) {
	DrcInlineMemFix fix;
	fix.wide=false;
	cache_addb(0x41);					// mov r8d,addr
	cache_addb(0x89);
	cache_addb((uint8_t)(0xc0u+(addr<<3u)));
	cache_addb(0x45);cache_addw(0xc189);			// mov r9d,r8d
	cache_addw(0x8141);cache_addb(0xe1);cache_addd(0xfff);	// and r9d,0xfff
	cache_addw(0x8141);cache_addb(0xf9);cache_addd(0xff8);	// cmp r9d,0xff8
	gen_im_jcc(fix,0x7);					// ja slow: crosses the page
	cache_addb(0x45);cache_addw(0xc189);			// mov r9d,r8d
	cache_addw(0xc141);cache_addb(0xe9);cache_addb(12);	// shr r9d,12
	gen_im_addr(10,&paging.tlb.read[0]);		// mov r10,&paging.tlb.read
	cache_addb(0x4f);cache_addb(0x8b);cache_addw(0xca14);	// mov r10,[r10+r9*8]
	cache_addb(0x4d);cache_addw(0xd285);			// test r10,r10
	gen_im_jcc(fix,0x4);					// jz slow: no direct pointer
	cache_addb(0x4b);cache_addb(0x8b);cache_addw(0x0204);	// mov rax,[r10+r8]
	cache_addw(0xbb49);cache_addq((uint64_t)(uintptr_t)dst);	// mov r11,dst
	cache_addb(0x49);cache_addb(0x89);cache_addb(0x03);	// mov [r11],rax
	cache_addw(0x00eb);					// jmp over the slow path
	uint8_t* done=cache.pos-1;
	gen_im_fill_all(fix);
	return done;
}

/* The segment limit check alone of a size byte operand (up to 108, the FPU's) at the 32-bit
 * linear address in addr through segment seg (Segs_check, regs.h), for a segment whose type
 * allows the access: returns the jump over the C check that follows (fill with gen_im_fill
 * after it); the other cases fall into the C check. Uses r8, r9. */
static uint8_t* gen_seg_limit_inline(HostReg addr,unsigned int size,bool write,unsigned int seg) {
	DrcInlineMemFix fix;
	fix.wide=false;
	gen_im_memop(0xf6,0,&Segs_check[seg].access,1,write?2:1);	// test byte [Segs_check.access],read 1 / write 2
	gen_im_jcc(fix,0x4);					// jz C
	cache_addb(0x41);					// mov r9d,addr
	cache_addb(0x89);
	cache_addb((uint8_t)(0xc1u+(addr<<3u)));
	gen_im_memop(0x2b,9,&Segs_check[seg].base,0,0);	// sub r9d,[Segs_check.base]: the offset
	cache_addw(0x8341);cache_addb(0xc1);cache_addb((uint8_t)(size-1));	// add r9d,size-1
	gen_im_jcc(fix,0x2);					// jc C: past FFFFFFFFh
	gen_im_memop(0x3b,9,&Segs_check[seg].limit,0,0);	// cmp r9d,[Segs_check.limit]
	gen_im_jcc(fix,0x7);					// ja C
	cache_addw(0x00eb);					// jmp over the C check
	uint8_t* done=cache.pos-1;
	gen_im_fill_all(fix);
	return done;
}

/* The segment limit check of a MOVS/LODS/STOS (dynrec_string_slow, info as there) for the common
 * cases: no REP (one access at (E)SI/(E)DI), or REP with DF=0 (count accesses upwards). When every
 * access is inside the limit of a Segs_fast segment, EAX=0 and a jump over the C call that follows
 * (returned, to be filled with gen_im_fill after it); else the C call decides. Uses r8-r11. */
static uint8_t* gen_string_limit_inline(uint32_t info) {
	DrcInlineMemFix fix;		// to the C call (rel32: both checks can exceed 127 bytes)
	fix.wide=true;
	const bool big=(info & 0x100u)!=0;
	const bool rep=(info & 0x80u)!=0;
	const unsigned int size=(info >> 4u) & 7u;
	const unsigned int shift=(size==4) ? 2u : (size==2 ? 1u : 0u);
	uint8_t* zero_count=nullptr;

	if (rep) {
		gen_im_memop(0x83,7,&cpu.direction,1,0);		// cmp dword [cpu.direction],0
		gen_im_jcc(fix,0xe);					// jle C: DF=1
		gen_im_memop(0x8b,10,&reg_ecx,0,0);			// mov r10d,[ecx]
		if (!big) { cache_addw(0x8141);cache_addb(0xe2);cache_addd(0xffff); }	// and r10d,0xffff
		cache_addb(0x45);cache_addw(0xd285);			// test r10d,r10d
		cache_addw(0x840f);cache_addd(0);			// jz ok: nothing is accessed
		zero_count=cache.pos-4;
	}
	for (unsigned int pass=0;pass<2;pass++) {
		unsigned int seg;
		const void* index_reg;
		uint8_t need;
		if (pass==0) {
			if ((info & 7u)==7u) continue;
			seg=info & 7u; index_reg=&reg_esi; need=1;
		} else {
			if (!(info & 8u)) continue;
			seg=es; index_reg=&reg_edi; need=(info & 0x200u) ? 1 : 2;	// bit 9: ES only read
		}
		gen_im_memop(0xf6,0,&Segs_fast[seg],1,need);		// test byte [Segs_fast+seg],need
		gen_im_jcc(fix,0x4);					// jz C
		gen_im_memop(0x8b,8,index_reg,0,0);			// mov r8d,[esi/edi]
		if (!big) { cache_addw(0x8141);cache_addb(0xe0);cache_addd(0xffff); }	// and r8d,0xffff
		if (rep) {
			cache_addb(0x4d);cache_addw(0xd189);		// mov r9,r10
			if (shift) { cache_addb(0x49);cache_addw(0xe1c1);cache_addb((uint8_t)shift); }	// shl r9,shift
			cache_addb(0x4f);cache_addw(0x448d);cache_addb(0x08);cache_addb(0xff);	// lea r8,[r8+r9-1]
		} else if (size>1) {
			cache_addb(0x49);cache_addw(0xc083);cache_addb((uint8_t)(size-1));	// add r8,size-1
		}
		if (!big) {
			cache_addb(0x49);cache_addw(0xf881);cache_addd(0xffff);	// cmp r8,0xffff
			gen_im_jcc(fix,0x7);				// ja C: wraps or crosses the 64 KB end
		}
		gen_im_memop(0x8b,9,&Segs.limit[seg],0,0);		// mov r9d,[Segs.limit+seg]
		cache_addb(0x4d);cache_addw(0xc839);			// cmp r8,r9
		gen_im_jcc(fix,0x7);					// ja C
	}
	if (zero_count) gen_im_fill32(zero_count);
	cache_addw(0xc031);						// xor eax,eax
	cache_addw(0x00eb);						// jmp over the C call
	uint8_t* done=cache.pos-1;
	gen_im_fill_all(fix);
	return done;
}

// op rm32,reg32 (op is the "r/m,reg" form) for any of rax..r15
static void gen_im_rr(uint8_t op,unsigned int reg,unsigned int rm) {
	gen_im_rex(reg,0,rm);
	cache_addb(op);
	cache_addb((uint8_t)(0xc0u|((reg&7u)<<3u)|(rm&7u)));
}

// lea dst32,[base+disp8] (base not rsp/r12)
static void gen_im_lea8(unsigned int dst,unsigned int base,int disp) {
	gen_im_rex(dst,0,base);
	cache_addb(0x8d);
	cache_addb((uint8_t)(0x40u|((dst&7u)<<3u)|(base&7u)));
	cache_addb((uint8_t)(int8_t)disp);
}

/* Fast path of PUSH (size bytes of val) and POP (into FC_RETOP, zero extended) through SS:ESP,
 * the work of dynrec_push_* / dynrec_pop_*: the new ESP from cpu.stack.mask/notmask at run
 * time, the SS limit check (Segs_check), the TLB access, then ESP. A stack the fast compare cannot
 * decide (past the limit), a page crossing or a page without a direct pointer go
 * to the slow path, the C call that follows. Returns the jump over it. Uses r8-r11 and EAX
 * (push) or FC_OP2 (pop) for the new ESP. */
static uint8_t* gen_stack_inline(bool push,unsigned int size,HostReg val) {
	DrcInlineMemFix fix;
	fix.wide=push;
	const unsigned int e=push ? HOST_EAX : FC_OP2;			// the new ESP

	gen_im_memop(0x8b,e,&reg_esp,0,0);				// mov e,[reg_esp]
	if (push) {
		gen_im_lea8(9,e,-(int)size);				// lea r9d,[e-size]
		gen_im_memop(0x23,9,&cpu.stack.mask,0,0);		// and r9d,[mask]: offset of the push
		gen_im_memop(0x23,e,&cpu.stack.notmask,0,0);		// and e,[notmask]
		gen_im_rr(0x09,9,e);					// or e,r9d: the new ESP
	} else {
		gen_im_rr(0x89,e,9);					// mov r9d,e
		gen_im_lea8(10,e,(int)size);				// lea r10d,[e+size]
		gen_im_memop(0x23,10,&cpu.stack.mask,0,0);		// and r10d,[mask]
		gen_im_memop(0x23,e,&cpu.stack.notmask,0,0);		// and e,[notmask]
		gen_im_rr(0x09,10,e);					// or e,r10d: the new ESP
		gen_im_memop(0x23,9,&cpu.stack.mask,0,0);		// and r9d,[mask]: offset of the pop
	}
	gen_im_memop(0xf6,0,&Segs_check[ss].access,1,3);		// test byte [Segs_check.access],3
	gen_im_jcc(fix,0x4);						// jz slow
	gen_im_memop(0x03,9,&Segs.phys[ss],0,0);			// add r9d,[Segs.phys+ss]: linear
	gen_im_rr(0x89,9,8);						// mov r8d,r9d
	gen_im_memop(0x2b,9,&Segs_check[ss].base,0,0);			// sub r9d,[Segs_check.base]
	cache_addw(0x8341);cache_addb(0xc1);cache_addb((uint8_t)(size-1));	// add r9d,size-1
	gen_im_jcc(fix,0x2);						// jc slow
	gen_im_memop(0x3b,9,&Segs_check[ss].limit,0,0);			// cmp r9d,[Segs_check.limit]
	gen_im_jcc(fix,0x7);						// ja slow
	gen_im_tlb_access(fix,push ? val : (HostReg)HOST_EAX,size,push);
	gen_im_memop(0x89,e,&reg_esp,0,0);				// mov [reg_esp],e

	cache_addw(0x00eb);						// jmp over the slow path
	uint8_t* done=cache.pos-1;
	gen_im_fill_all(fix);
	return done;
}

/* Inline condition for Jcc and LOOPE/LOOPNE (cc is the x86 condition code, BR_* order) when
 * lflags.type is ftype, the type of the block's last flag-setting instruction: the operation
 * is redone on the host from the lazy flag operands and SETcc gives the result in FC_RETOP.
 * Any other type at run time goes to the slow path, the C getter call that follows. Covers
 * ADD, ADC, SUB/CMP, SBB, AND/OR/XOR/TEST, NEG, and INC/DEC (ADC and SBB start from the carry
 * in lflags.oldcf, INC and DEC keep the one in reg_flags). PF is the host parity of the low
 * result byte, as get_PF. SHL/SHR/SAR: ZF, SF and PF from the result for any count; the conditions with CF or
 * OF only for a count of 1 (checked at run time), the one count where those flags are defined
 * and the getters give what the host does.
 * Returns the jump over the slow path, or nullptr when there is no inline form. */
#define DRC_INLINE_CONDITIONS

static uint8_t* gen_branchflag_inline(unsigned int cc,Bitu ftype) {
	enum { K_ADD, K_ADC, K_SUB, K_SBB, K_LOGIC, K_INC, K_DEC, K_NEG, K_SHL, K_SHR, K_SAR } kind;
	Bitu size;
	if (ftype>=t_ADDb && ftype<=t_ADDd) { kind=K_ADD; size=ftype-t_ADDb; }
	else if (ftype>=t_ADCb && ftype<=t_ADCd) { kind=K_ADC; size=ftype-t_ADCb; }
	else if (ftype>=t_SUBb && ftype<=t_SUBd) { kind=K_SUB; size=ftype-t_SUBb; }
	else if (ftype>=t_SBBb && ftype<=t_SBBd) { kind=K_SBB; size=ftype-t_SBBb; }
	else if (ftype>=t_CMPb && ftype<=t_CMPd) { kind=K_SUB; size=ftype-t_CMPb; }
	else if (ftype>=t_ORb && ftype<=t_ORd) { kind=K_LOGIC; size=ftype-t_ORb; }
	else if (ftype>=t_ANDb && ftype<=t_ANDd) { kind=K_LOGIC; size=ftype-t_ANDb; }
	else if (ftype>=t_XORb && ftype<=t_XORd) { kind=K_LOGIC; size=ftype-t_XORb; }
	else if (ftype>=t_TESTb && ftype<=t_TESTd) { kind=K_LOGIC; size=ftype-t_TESTb; }
	else if (ftype>=t_INCb && ftype<=t_INCd) { kind=K_INC; size=ftype-t_INCb; }
	else if (ftype>=t_DECb && ftype<=t_DECd) { kind=K_DEC; size=ftype-t_DECb; }
	else if (ftype>=t_NEGb && ftype<=t_NEGd) { kind=K_NEG; size=ftype-t_NEGb; }
	else if (ftype>=t_SHLb && ftype<=t_SHLd) { kind=K_SHL; size=ftype-t_SHLb; }
	else if (ftype>=t_SHRb && ftype<=t_SHRd) { kind=K_SHR; size=ftype-t_SHRb; }
	else if (ftype>=t_SARb && ftype<=t_SARd) { kind=K_SAR; size=ftype-t_SARb; }
	else return nullptr;
	if (ftype>127) return nullptr;

	DrcInlineMemFix fix;
	gen_im_memop(0x83,7,&lflags.type,1,(uint8_t)ftype);		// cmp dword [lflags.type],ftype
	gen_im_jcc(fix,0x5);						// jne slow

	const uint8_t pfx=(size==1) ? 0x66 : 0;			// word operands
	const uint8_t w=(size==0) ? 0 : 1;				// byte opcodes are one lower
	switch (kind) {
	case K_ADD:
		gen_im_memop((uint8_t)(0x8a + w),0,&lflags.var1,0,0,pfx);	// mov al/ax/eax,[var1]
		gen_im_memop((uint8_t)(0x02 + w),0,&lflags.var2,0,0,pfx);	// add al/ax/eax,[var2]
		break;
	case K_SUB:
		gen_im_memop((uint8_t)(0x8a + w),0,&lflags.var1,0,0,pfx);	// mov al/ax/eax,[var1]
		gen_im_memop((uint8_t)(0x3a + w),0,&lflags.var2,0,0,pfx);	// cmp al/ax/eax,[var2]
		break;
	case K_ADC:
	case K_SBB:
		gen_im_memop(0x8a,8,&lflags.oldcf,0,0);				// mov r8b,[oldcf] (0 or 1)
		cache_addb(0x41);cache_addw(0xc080);cache_addb(0xff);		// add r8b,0xff: CF=oldcf
		gen_im_memop((uint8_t)(0x8a + w),0,&lflags.var1,0,0,pfx);	// mov al/ax/eax,[var1]
		gen_im_memop((uint8_t)((kind==K_ADC ? 0x12 : 0x1a) + w),0,&lflags.var2,0,0,pfx);	// adc/sbb al/ax/eax,[var2]
		break;
	case K_LOGIC:
		gen_im_memop((uint8_t)(0x8a + w),0,&lflags.res,0,0,pfx);	// mov al/ax/eax,[res]
		if (pfx) cache_addb(pfx);
		cache_addb((uint8_t)(0x84 + w));cache_addb(0xc0);		// test al/ax/eax,same
		break;
	case K_SHL:
	case K_SHR:
	case K_SAR:
		if (cc!=0x4 && cc!=0x5 && cc!=0x8 && cc!=0x9 && cc!=0xa && cc!=0xb) {	// CF or OF
			gen_im_memop(0x80,7,&lflags.var2,1,1);			// cmp byte [var2],1
			gen_im_jcc(fix,0x5);					// jne slow
			gen_im_memop((uint8_t)(0x8a + w),0,&lflags.var1,0,0,pfx);	// mov al/ax/eax,[var1]
			if (pfx) cache_addb(pfx);
			cache_addb((uint8_t)(0xd0 + w));			// shl/shr/sar al/ax/eax,1
			cache_addb(kind==K_SHL ? 0xe0 : (kind==K_SHR ? 0xe8 : 0xf8));
		} else {
			gen_im_memop((uint8_t)(0x8a + w),0,&lflags.res,0,0,pfx);	// mov al/ax/eax,[res]
			if (pfx) cache_addb(pfx);
			cache_addb((uint8_t)(0x84 + w));cache_addb(0xc0);	// test al/ax/eax,same
		}
		break;
	case K_NEG:
		gen_im_memop((uint8_t)(0x8a + w),0,&lflags.var1,0,0,pfx);	// mov al/ax/eax,[var1]
		if (pfx) cache_addb(pfx);
		cache_addb((uint8_t)(0xf6 + w));cache_addb(0xd8);		// neg al/ax/eax
		break;
	case K_INC:
	case K_DEC:
		if (cc==2 || cc==3 || cc==6 || cc==7) {				// B, NB, BE, NBE: CF is kept
			gen_im_memop(0x8a,8,&reg_flags,0,0);			// mov r8b,[reg_flags]
			cache_addb(0x41);cache_addw(0xe8d0);			// shr r8b,1: CF
		}
		gen_im_memop((uint8_t)(0x8a + w),0,&lflags.var1,0,0,pfx);	// mov al/ax/eax,[var1]
		if (pfx) cache_addb(pfx);
		cache_addb((uint8_t)(0xfe + w));cache_addb(kind==K_INC ? 0xc0 : 0xc8);	// inc/dec al/ax/eax
		break;
	}
	cache_addb(0x0f);cache_addb((uint8_t)(0x90+cc));cache_addb(0xc0);	// setcc al
	cache_addb(0x0f);cache_addw(0xc0b6);					// movzx eax,al

	cache_addw(0x00eb);						// jmp over the slow path
	uint8_t* done=cache.pos-1;
	gen_im_fill_all(fix);
	return done;
}


/* Block exits whose target is only known at run time (near RET, JMP/CALL Ev, far
 * transfers, INT, mode changes; dyn_return(BR_Normal)) jump to a shared stub instead of
 * returning to the run loop. The stub looks the linear CS:EIP up in dyn_dispatch, which the
 * run loop fills, and jumps to the block when the entry still describes it: the TLB read
 * handler of the page is the block's code page, the block starts at that offset and is in
 * use (Clear() drops page.handler, continuation blocks have no hash index). That is what
 * the run loop's MakeCodePage + FindCacheBlock would find. Anything else returns BR_Normal
 * as before. As in the dynamic_x86 core (core_dyn_x86/risc_x64.h). */
#define DRC_DISPATCH
#define DRC_DISPATCH_BITS 12u
#define DRC_DISPATCH_SIZE (1u << DRC_DISPATCH_BITS)
static struct DrcDispatchEntry {
	uint32_t lin;
	uint32_t unused;
	CacheBlockDynRec * block;
} drc_dispatch[DRC_DISPATCH_SIZE];
static uint8_t * drc_dispatch_stub = nullptr;	/* executable address */

static INLINE void gen_dispatch_note(uint32_t lin,CacheBlockDynRec * block) {
	DrcDispatchEntry &e = drc_dispatch[(lin ^ (lin >> DRC_DISPATCH_BITS)) & (DRC_DISPATCH_SIZE - 1u)];
	e.lin = lin;
	e.block = block;
}

/* the lookup at cache.pos (the link block page): jumps to the block on a hit and falls
 * through on a miss, where the caller emits the BR_Normal return */
static void gen_dispatch_init(void) {
	DrcInlineMemFix fix;
	memset(drc_dispatch,0,sizeof(drc_dispatch));
	drc_dispatch[0].lin = 1;	// no block yet: slot 0 must not match linear address 0, which belongs there; 1 does not
	drc_dispatch_stub=(uint8_t*)cache_rwtox(cache.pos);

	gen_im_memop(0x8b,0,&Segs.phys[cs],0,0);			// mov eax,[cs base]
	gen_im_memop(0x03,0,&reg_eip,0,0);				// add eax,[eip]
	cache_addw(0xc189);						// mov ecx,eax
	cache_addw(0xe9c1);cache_addb(DRC_DISPATCH_BITS);		// shr ecx,DRC_DISPATCH_BITS
	cache_addw(0xc131);						// xor ecx,eax
	cache_addw(0xe181);cache_addd(DRC_DISPATCH_SIZE-1u);		// and ecx,size-1
	cache_addw(0xe1c1);cache_addb(4);				// shl ecx,4
	gen_im_addr(2,&drc_dispatch[0]);	// mov rdx,drc_dispatch
	cache_addb(0x3b);cache_addw(0x0a04);				// cmp eax,[rdx+rcx]
	gen_im_jcc(fix,0x5);						// jne miss
	cache_addb(0x4c);cache_addb(0x8b);cache_addw(0x0a44);cache_addb(8);	// mov r8,[rdx+rcx+8]: the block
	cache_addb(0x41);cache_addw(0xc189);				// mov r9d,eax
	cache_addb(0x41);cache_addw(0xe9c1);cache_addb(12);		// shr r9d,12
	gen_im_addr(10,&paging.tlb.readhandler[0]);		// mov r10,readhandler
	cache_addb(0x4f);cache_addb(0x8b);cache_addw(0xca0c);		// mov r9,[r10+r9*8]
	cache_addb(0x4d);cache_addw(0x883b);cache_addd((uint32_t)offsetof(CacheBlockDynRec,page.handler));	// cmp r9,[r8+page.handler]
	gen_im_jcc(fix,0x5);						// jne miss
	cache_addb(0x45);cache_addw(0xb70f);cache_addb(0x90);cache_addd((uint32_t)offsetof(CacheBlockDynRec,page.start));	// movzx r10d,word [r8+page.start]
	cache_addb(0x41);cache_addw(0xc389);				// mov r11d,eax
	cache_addb(0x41);cache_addw(0xe381);cache_addd(0xfff);		// and r11d,0fffh
	cache_addb(0x45);cache_addw(0xd33b);				// cmp r10d,r11d
	gen_im_jcc(fix,0x5);						// jne miss
	cache_addb(0x49);cache_addw(0xb883);cache_addd((uint32_t)offsetof(CacheBlockDynRec,hash.index));cache_addb(0);	// cmp qword [r8+hash.index],0
	gen_im_jcc(fix,0x4);						// je miss
	cache_addb(0x41);cache_addw(0xa0ff);cache_addd((uint32_t)offsetof(CacheBlockDynRec,cache.xstart));	// jmp [r8+cache.xstart]
	gen_im_fill_all(fix);
}

/* jmp to the dispatch stub (rel32 between executable addresses of the code cache) */
static void gen_dispatch_jmp(void) {
	cache_addb(0xe9);
	cache_addd((uint32_t)(drc_dispatch_stub - ((uint8_t*)cache_rwtox(cache.pos) + 4)));
}

/* code that continues on another page is checked inline (dyn_jmp_link, dyn_check_crosspage in
 * decoder_basic.h; core_dyn_x86/risc_x64.h has the same) */
#define DRC_PAGE_CHECK

static void gen_jmp_x(uint8_t * xto) {
	cache_addb(0xe9);						// jmp rel32
	cache_addd((uint32_t)(xto - ((uint8_t*)cache_rwtox(cache.pos) + 4)));
}

/* rcx: what the TLB has for the page of CS:EIP, or for the one after it */
static void gen_load_code_tlb(bool next_page) {
	gen_im_memop(0x8b,1,&Segs.phys[cs],0,0);			// mov ecx,[cs base]
	gen_im_memop(0x03,1,&reg_eip,0,0);				// add ecx,[eip]
	cache_addw(0xe9c1);cache_addb(12);				// shr ecx,12
	gen_im_addr(0,&paging.tlb.readhandler[0]);			// mov rax,readhandler
	cache_addd(0xc84c8b48);cache_addb(next_page ? 8 : 0);		// mov rcx,[rax+rcx*8(+8)]
}

/* gen_jmp_ptr for a link to a block on another page: only while the TLB maps that page to the
 * code page of the block. The run loop handles the rest, and links it anew. The check is in a stub,
 * short jumps go over the exits of LOOP and Jcc. */
static uint8_t * drc_link_check_stub[2] = {nullptr,nullptr};	/* executable addresses */
static void gen_jmp_link_checked(void * ptr,Bitu index) {
	cache_addw(0xba48);cache_addq((uint64_t)ptr);			// mov rdx,&link.to
	gen_jmp_x(drc_link_check_stub[index]);
}

/* write the stub at cache.pos (in the link block page) */
static void gen_link_check_init(Bitu index) {
	DrcInlineMemFix fix;
	drc_link_check_stub[index]=(uint8_t*)cache_rwtox(cache.pos);
	cache_addb(0x48);cache_addw(0x128b);				// mov rdx,[rdx]
	gen_load_code_tlb(false);
	cache_addb(0x48);cache_addw(0x8a3b);cache_addd((uint32_t)offsetof(CacheBlockDynRec,page.handler));	// cmp rcx,[rdx+page.handler]
	gen_im_jcc(fix,0x5);						// jne miss
	cache_addw(0xa2ff);cache_addd((uint32_t)offsetof(CacheBlockDynRec,cache.xstart));	// jmp [rdx+cache.xstart]
	gen_im_fill_all(fix);
	gen_jmp_x(link_blocks[index].cache.xstart);
}

/* jumps to xto when the TLB maps the page after the one of CS:EIP to next_page, else falls through */
static void gen_jmp_next_page_is(CodePageHandlerDynRec * next_page,uint8_t * xto) {
	DrcInlineMemFix fix;
	gen_load_code_tlb(true);
	cache_addw(0xb848);cache_addq((uint64_t)next_page);		// mov rax,next_page
	cache_addb(0x48);cache_addw(0xc83b);				// cmp rcx,rax
	gen_im_jcc(fix,0x5);						// jne miss
	gen_jmp_x(xto);
	gen_im_fill_all(fix);
}


/* The checks after each x87 instruction (dyn_fpu_post_instruction) test the pending
 * exception and IRQ state inline instead of calling C every time (decoder.h). */
#define DRC_INLINE_FPU_CHECKS

// no unmasked exception pending ((sw & ~cw & 3Fh) == 0): a jz to fill with gen_im_fill
static uint8_t* gen_fpu_no_unmasked_exception(void) {
	gen_im_memop(0x8b,HOST_EAX,&fpu.cw.reg,0,0,0x66);	// mov ax,[fpu.cw]
	cache_addw(0xd0f7);					// not eax
	gen_im_memop(0x23,HOST_EAX,&fpu.sw.reg,0,0,0x66);	// and ax,[fpu.sw]
	cache_addb(0xa8);cache_addb(FPUStatusWord::exceptionMask);	// test al,3Fh
	cache_addw(0x0074);					// jz over the call
	return cache.pos-1;
}

// CR0.EM and CR0.TS clear: a jz to fill with gen_im_fill
static uint8_t* gen_fpu_no_coprocessor_exception(void) {
	gen_im_memop(0xf6,0,&cpu.cr0,1,CR0_FPUEMULATION|CR0_TASKSWITCH);	// test byte [cpu.cr0],EM|TS
	cache_addw(0x0074);					// jz over the call
	return cache.pos-1;
}

/* x87 instructions run on the host FPU while the guest has every x87 exception masked
 * (dyn_fpu_dh.h). Needs long double to be the x87 format: the common FPU registers are
 * copied as they are. */
#if defined(HAS_LONG_DOUBLE) && C_FPU
#define DRC_DH_FPU
#endif
