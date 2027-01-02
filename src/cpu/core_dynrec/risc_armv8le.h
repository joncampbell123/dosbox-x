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



/* ARMv8 (little endian, 64-bit) backend by M-HT */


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

// use FC_REGS_ADDR to hold the address of "cpu_regs" and to access it using FC_REGS_ADDR
#define DRC_USE_REGS_ADDR
// use FC_SEGS_ADDR to hold the address of "Segs" and to access it using FC_SEGS_ADDR
#define DRC_USE_SEGS_ADDR

// register mapping
typedef uint8_t HostReg;

// registers
#define HOST_r0		 0
#define HOST_r1		 1
#define HOST_r2		 2
#define HOST_r3		 3
#define HOST_r4		 4
#define HOST_r5		 5
#define HOST_r6		 6
#define HOST_r7		 7
#define HOST_r8		 8
#define HOST_r9		 9
#define HOST_r10	10
#define HOST_r11	11
#define HOST_r12	12
#define HOST_r13	13
#define HOST_r14	14
#define HOST_r15	15
#define HOST_r16	16
#define HOST_r17	17
#define HOST_r18	18
#define HOST_r19	19
#define HOST_r20	20
#define HOST_r21	21
#define HOST_r22	22
#define HOST_r23	23
#define HOST_r24	24
#define HOST_r25	25
#define HOST_r26	26
#define HOST_r27	27
#define HOST_r28	28
#define HOST_r29	29
#define HOST_r30	30
// special registers
#define HOST_sp		31
#define HOST_zr		31

// register aliases
// 32-bit registers
#define HOST_w0		HOST_r0
#define HOST_w1		HOST_r1
#define HOST_w2		HOST_r2
#define HOST_w3		HOST_r3
#define HOST_w4		HOST_r4
#define HOST_w5		HOST_r5
#define HOST_w6		HOST_r6
#define HOST_w7		HOST_r7
#define HOST_w8		HOST_r8
#define HOST_w9		HOST_r9
#define HOST_w10	HOST_r10
#define HOST_w11	HOST_r11
#define HOST_w12	HOST_r12
#define HOST_w13	HOST_r13
#define HOST_w14	HOST_r14
#define HOST_w15	HOST_r15
#define HOST_w16	HOST_r16
#define HOST_w17	HOST_r17
#define HOST_w18	HOST_r18
#define HOST_w19	HOST_r19
#define HOST_w20	HOST_r20
#define HOST_w21	HOST_r21
#define HOST_w22	HOST_r22
#define HOST_w23	HOST_r23
#define HOST_w24	HOST_r24
#define HOST_w25	HOST_r25
#define HOST_w26	HOST_r26
#define HOST_w27	HOST_r27
#define HOST_w28	HOST_r28
#define HOST_w29	HOST_r29
#define HOST_w30	HOST_r30
#define HOST_wsp	HOST_sp
#define HOST_wzr	HOST_zr
// 64-bit registers
#define HOST_x0		HOST_r0
#define HOST_x1		HOST_r1
#define HOST_x2		HOST_r2
#define HOST_x3		HOST_r3
#define HOST_x4		HOST_r4
#define HOST_x5		HOST_r5
#define HOST_x6		HOST_r6
#define HOST_x7		HOST_r7
#define HOST_x8		HOST_r8
#define HOST_x9		HOST_r9
#define HOST_x10	HOST_r10
#define HOST_x11	HOST_r11
#define HOST_x12	HOST_r12
#define HOST_x13	HOST_r13
#define HOST_x14	HOST_r14
#define HOST_x15	HOST_r15
#define HOST_x16	HOST_r16
#define HOST_x17	HOST_r17
#define HOST_x18	HOST_r18
#define HOST_x19	HOST_r19
#define HOST_x20	HOST_r20
#define HOST_x21	HOST_r21
#define HOST_x22	HOST_r22
#define HOST_x23	HOST_r23
#define HOST_x24	HOST_r24
#define HOST_x25	HOST_r25
#define HOST_x26	HOST_r26
#define HOST_x27	HOST_r27
#define HOST_x28	HOST_r28
#define HOST_x29	HOST_r29
#define HOST_x30	HOST_r30
#define HOST_xzr	HOST_zr
#define HOST_ip0	HOST_r16
#define HOST_ip1	HOST_r17
#define HOST_fp		HOST_r29
#define HOST_lr		HOST_r30


// temporary registers
#define temp1 HOST_r10
#define temp2 HOST_r11
#define temp3 HOST_r12

// register that holds function return values
#define FC_RETOP HOST_r0

// register used for address calculations,
#define FC_ADDR HOST_r19			// has to be saved across calls, see DRC_PROTECT_ADDR_REG

// register that holds the first parameter
#define FC_OP1 HOST_r0

// register that holds the second parameter
#define FC_OP2 HOST_r1

// special register that holds the third parameter for _R3 calls (byte accessible)
#define FC_OP3 HOST_r2

// register that holds byte-accessible temporary values
#define FC_TMP_BA1 HOST_r0

// register that holds byte-accessible temporary values
#define FC_TMP_BA2 HOST_r1

// temporary register for LEA
#define TEMP_REG_DRC HOST_r9

// callee-saved registers that hold the TLB tables while generated code runs (gen_run_code)
#define DRC_TLB_READ HOST_x23
#define DRC_TLB_WRITE HOST_x24
#define DRC_TLB_WRITEHANDLER HOST_x25
#define DRC_TLB_READHANDLER HOST_x26
// callee-saved register that holds &lflags while generated code runs (gen_run_code)
#define DRC_LFLAGS_ADDR HOST_x27

#if C_FPU
// register that holds the address of fpu, for the MMX and XMM registers (dyn_media_neon.h)
#define DRC_FPU_ADDR HOST_x28
#endif

// used to hold the address of "cpu_regs" - preferably filled in function gen_run_code
#define FC_REGS_ADDR HOST_r20

// used to hold the address of "Segs" - preferably filled in function gen_run_code
#define FC_SEGS_ADDR HOST_r21

// used to hold the address of "core_dynrec.readdata" - filled in function gen_run_code
#define readdata_addr HOST_r22


// instruction encodings

// move
// mov dst, src, lsl #imm
#define MOV_REG_LSL_IMM(dst, src, imm) ORR_REG_LSL_IMM(dst, HOST_wzr, src, imm)
// movz dst, #(imm lsl simm)		@	0 <= imm <= 65535	&	simm = 0/16
#define MOVZ(dst, imm, simm) (0x52800000 + (dst) + ((imm) << 5) + ((simm)?0x00200000:0) )
// movn dst, #(imm lsl simm)		@	0 <= imm <= 65535	&	simm = 0/16
#define MOVN(dst, imm, simm) (0x12800000 + (dst) + ((imm) << 5) + ((simm)?0x00200000:0) )
// movk dst, #(imm lsl simm)		@	0 <= imm <= 65535	&	simm = 0/16
#define MOVK(dst, imm, simm) (0x72800000 + (dst) + ((imm) << 5) + ((simm)?0x00200000:0) )
// movz dst, #(imm lsl simm)		@	0 <= imm <= 65535	&	simm = 0/16/32/48
#define MOVZ64(dst, imm, simm) (0xd2800000 + (dst) + ((imm) << 5) + (((simm) >> 4) << 21) )
// movk dst, #(imm lsl simm)		@	0 <= imm <= 65535	&	simm = 0/16/32/48
#define MOVK64(dst, imm, simm) (0xf2800000 + (dst) + ((imm) << 5) + (((simm) >> 4) << 21) )
// lslv dst, src, rreg
#define LSLV(dst, src, rreg) (0x1ac02000 + (dst) + ((src) << 5) + ((rreg) << 16) )
// lsrv dst, src, rreg
#define LSRV(dst, src, rreg) (0x1ac02400 + (dst) + ((src) << 5) + ((rreg) << 16) )
// asrv dst, src, rreg
#define ASRV(dst, src, rreg) (0x1ac02800 + (dst) + ((src) << 5) + ((rreg) << 16) )
// rorv dst, src, rreg
#define RORV(dst, src, rreg) (0x1ac02c00 + (dst) + ((src) << 5) + ((rreg) << 16) )
// lslv dst, src, rreg
#define LSLV64(dst, src, rreg) (0x9ac02000 + (dst) + ((src) << 5) + ((rreg) << 16) )
// lsrv dst, src, rreg
#define LSRV64(dst, src, rreg) (0x9ac02400 + (dst) + ((src) << 5) + ((rreg) << 16) )
// lsr dst, src, #imm
#define LSR64_IMM(dst, src, imm) UBFM64(dst, src, imm, 63)

// arithmetic
// add dst, src, #(imm lsl simm)		@	0 <= imm <= 4095	&	simm = 0/12
#define ADD_IMM(dst, src, imm, simm) (0x11000000 + (dst) + ((src) << 5) + ((imm) << 10) + ((simm)?0x00400000:0) )
// add dst, src1, src2, lsl #imm
#define ADD_REG_LSL_IMM(dst, src1, src2, imm) (0x0b000000 + (dst) + ((src1) << 5) + ((src2) << 16) + ((imm) << 10) )
// sub dst, src, #(imm lsl simm)		@	0 <= imm <= 4095	&	simm = 0/12
#define SUB_IMM(dst, src, imm, simm) (0x51000000 + (dst) + ((src) << 5) + ((imm) << 10) + ((simm)?0x00400000:0) )
// sub dst, src1, src2, lsl #imm
#define SUB_REG_LSL_IMM(dst, src1, src2, imm) (0x4b000000 + (dst) + ((src1) << 5) + ((src2) << 16) + ((imm) << 10) )
// cmp src, #(imm lsl simm)		@	0 <= imm <= 4095	&	simm = 0/12
#define CMP_IMM(src, imm, simm) (0x7100001f + ((src) << 5) + ((imm) << 10) + ((simm)?0x00400000:0) )
// nop
#define NOP (0xd503201f)

// logical
// and dst, src1, src2, lsl #imm		@	0 <= imm <= 31
#define AND_REG_LSL_IMM(dst, src1, src2, imm) (0x0a000000 + (dst) + ((src1) << 5) + ((src2) << 16) + ((imm) << 10) )
// orr dst, src1, src2, lsl #imm		@	0 <= imm <= 31
#define ORR_REG_LSL_IMM(dst, src1, src2, imm) (0x2a000000 + (dst) + ((src1) << 5) + ((src2) << 16) + ((imm) << 10) )
// eor dst, src1, src2, lsl #imm		@	0 <= imm <= 31
#define EOR_REG_LSL_IMM(dst, src1, src2, imm) (0x4a000000 + (dst) + ((src1) << 5) + ((src2) << 16) + ((imm) << 10) )
// bic dst, src1, src2, lsl #imm		@	0 <= imm <= 31
#define BIC_REG_LSL_IMM(dst, src1, src2, imm) (0x0a200000 + (dst) + ((src1) << 5) + ((src2) << 16) + ((imm) << 10) )
// and dst, src1, src2, lsl #imm		@	0 <= imm <= 63
#define AND64_REG_LSL_IMM(dst, src1, src2, imm) (0x8a000000 + (dst) + ((src1) << 5) + ((src2) << 16) + ((imm) << 10) )

// load
// ldr reg, [pc, #imm]		@	-1M <= imm < 1M	&	imm mod 4 = 0
#define LDR64_PC(reg, imm) (0x58000000 + (reg) + (((imm) << 3) & 0x00ffffe0) )
// ldp reg1, reg2 [addr, #imm]		@	-512 <= imm < 512	&	imm mod 8 = 0
#define LDP64_IMM(reg1, reg2, addr, imm) (0xa9400000 + (reg1) + ((reg2) << 10) + ((addr) << 5) + ((imm) << 12) )
// ldr reg, [addr, #imm]		@	0 <= imm < 32768	&	imm mod 8 = 0
#define LDR64_IMM(reg, addr, imm) (0xf9400000 + (reg) + ((addr) << 5) + ((imm) << 7) )
// ldr reg, [addr, #imm]		@	0 <= imm < 16384	&	imm mod 4 = 0
#define LDR_IMM(reg, addr, imm) (0xb9400000 + (reg) + ((addr) << 5) + ((imm) << 8) )
// ldrh reg, [addr, #imm]		@	0 <= imm < 8192	&	imm mod 2 = 0
#define LDRH_IMM(reg, addr, imm) (0x79400000 + (reg) + ((addr) << 5) + ((imm) << 9) )
// ldrb reg, [addr, #imm]		@	0 <= imm < 4096
#define LDRB_IMM(reg, addr, imm) (0x39400000 + (reg) + ((addr) << 5) + ((imm) << 10) )
// ldr reg, [addr1, addr2, lsl #imm]		@	imm = 0/2
#define LDR64_REG_LSL_IMM(reg, addr1, addr2, imm) (0xf8606800 + (reg) + ((addr1) << 5) + ((addr2) << 16) + ((imm)?0x00001000:0) )
// ldur reg, [addr, #imm]		@	-256 <= imm < 256
#define LDUR64_IMM(reg, addr, imm) (0xf8400000 + (reg) + ((addr) << 5) + (((imm) << 12) & 0x001ff000) )
// ldur reg, [addr, #imm]		@	-256 <= imm < 256
#define LDUR_IMM(reg, addr, imm) (0xb8400000 + (reg) + ((addr) << 5) + (((imm) << 12) & 0x001ff000) )
// ldurh reg, [addr, #imm]		@	-256 <= imm < 256
#define LDURH_IMM(reg, addr, imm) (0x78400000 + (reg) + ((addr) << 5) + (((imm) << 12) & 0x001ff000) )
// ldurb reg, [addr, #imm]		@	-256 <= imm < 256
#define LDURB_IMM(reg, addr, imm) (0x38400000 + (reg) + ((addr) << 5) + (((imm) << 12) & 0x001ff000) )

// store
// stp reg1, reg2 [addr, #imm]		@	-512 <= imm < 512	&	imm mod 8 = 0
#define STP64_IMM(reg1, reg2, addr, imm) (0xa9000000 + (reg1) + ((reg2) << 10) + ((addr) << 5) + ((imm) << 12) )
// str reg, [addr, #imm]		@	0 <= imm < 32768	&	imm mod 8 = 0
#define STR64_IMM(reg, addr, imm) (0xf9000000 + (reg) + ((addr) << 5) + ((imm) << 7) )
// str reg, [addr, #imm]		@	0 <= imm < 16384	&	imm mod 4 = 0
#define STR_IMM(reg, addr, imm) (0xb9000000 + (reg) + ((addr) << 5) + ((imm) << 8) )
// strh reg, [addr, #imm]		@	0 <= imm < 8192	&	imm mod 2 = 0
#define STRH_IMM(reg, addr, imm) (0x79000000 + (reg) + ((addr) << 5) + ((imm) << 9) )
// strb reg, [addr, #imm]		@	0 <= imm < 4096
#define STRB_IMM(reg, addr, imm) (0x39000000 + (reg) + ((addr) << 5) + ((imm) << 10) )
// stur reg, [addr, #imm]		@	-256 <= imm < 256
#define STUR64_IMM(reg, addr, imm) (0xf8000000 + (reg) + ((addr) << 5) + (((imm) << 12) & 0x001ff000) )
// stur reg, [addr, #imm]		@	-256 <= imm < 256
#define STUR_IMM(reg, addr, imm) (0xb8000000 + (reg) + ((addr) << 5) + (((imm) << 12) & 0x001ff000) )
// sturh reg, [addr, #imm]		@	-256 <= imm < 256
#define STURH_IMM(reg, addr, imm) (0x78000000 + (reg) + ((addr) << 5) + (((imm) << 12) & 0x001ff000) )
// sturb reg, [addr, #imm]		@	-256 <= imm < 256
#define STURB_IMM(reg, addr, imm) (0x38000000 + (reg) + ((addr) << 5) + (((imm) << 12) & 0x001ff000) )

// branch
// bgt pc+imm		@	0 <= imm < 1M	&	imm mod 4 = 0
#define BGT_FWD(imm) (0x5400000c + ((imm) << 3) )
// b pc+imm		@	0 <= imm < 128M	&	imm mod 4 = 0
#define B_FWD(imm) (0x14000000 + ((imm) >> 2) )
// br reg
#define BR(reg) (0xd61f0000 + ((reg) << 5) )
// blr reg
#define BLR_REG(reg) (0xd63f0000 + ((reg) << 5) )
// bl pc+imm		@	-128M <= imm < 128M	&	imm mod 4 = 0
#define BL_IMM(imm) (0x94000000 + ((((uint32_t)(imm)) >> 2) & 0x03ffffff) )
// cbz reg, pc+imm		@	0 <= imm < 1M	&	imm mod 4 = 0
#define CBZ_FWD(reg, imm) (0x34000000 + (reg) + ((imm) << 3) )
// cbnz reg, pc+imm		@	0 <= imm < 1M	&	imm mod 4 = 0
#define CBNZ_FWD(reg, imm) (0x35000000 + (reg) + ((imm) << 3) )
// ret reg
#define RET_REG(reg) (0xd65f0000 + ((reg) << 5) )
// ret
#define RET RET_REG(HOST_x30)

// extend
// sxth dst, src
#define SXTH(dst, src) SBFM(dst, src, 0, 15)
// sxtb dst, src
#define SXTB(dst, src) SBFM(dst, src, 0, 7)
// uxth dst, src
#define UXTH(dst, src) UBFM(dst, src, 0, 15)
// uxtb dst, src
#define UXTB(dst, src) UBFM(dst, src, 0, 7)

// bit field
// bfi dst, src, #lsb, #width		@	lsb >= 0, width >= 1, lsb+width <= 32
#define BFI(dst, src, lsb, width) BFM(dst, src, (32 - (lsb)) & 0x1f, (width) - 1)
// bfm dst, src, #rimm, #simm		@	0 <= rimm < 32, 0 <= simm < 32
#define BFM(dst, src, rimm, simm) (0x33000000 + (dst) + ((src) << 5) + ((rimm) << 16) + ((simm) << 10) )
// sbfm dst, src, #rimm, #simm		@	0 <= rimm < 32, 0 <= simm < 32
#define SBFM(dst, src, rimm, simm) (0x13000000 + (dst) + ((src) << 5) + ((rimm) << 16) + ((simm) << 10) )
// ubfm dst, src, #rimm, #simm		@	0 <= rimm < 32, 0 <= simm < 32
#define UBFM(dst, src, rimm, simm) (0x53000000 + (dst) + ((src) << 5) + ((rimm) << 16) + ((simm) << 10) )
// bfi dst, src, #lsb, #width		@	lsb >= 0, width >= 1, lsb+width <= 64
#define BFI64(dst, src, lsb, width) BFM64(dst, src, (64 - (lsb)) & 0x3f, (width) - 1)
// bfm dst, src, #rimm, #simm		@	0 <= rimm < 64, 0 <= simm < 64
#define BFM64(dst, src, rimm, simm) (0xb3400000 + (dst) + ((src) << 5) + ((rimm) << 16) + ((simm) << 10) )
// ubfm dst, src, #rimm, #simm		@	0 <= rimm < 64, 0 <= simm < 64
#define UBFM64(dst, src, rimm, simm) (0xd3400000 + (dst) + ((src) << 5) + ((rimm) << 16) + ((simm) << 10) )


// move a full register from reg_src to reg_dst
static void gen_mov_regs(HostReg reg_dst,HostReg reg_src) {
	if(reg_src == reg_dst) return;
	cache_addd( MOV_REG_LSL_IMM(reg_dst, reg_src, 0) );      // mov reg_dst, reg_src
}

// move a 32bit constant value into dest_reg
static void gen_mov_dword_to_reg_imm(HostReg dest_reg,uint32_t imm) {
	if ( (imm & 0xffff0000) == 0 ) {
		cache_addd( MOVZ(dest_reg, imm, 0) );               // movz dest_reg, #imm
	} else if ( (imm & 0x0000ffff) == 0 ) {
		cache_addd( MOVZ(dest_reg, imm >> 16, 16) );        // movz dest_reg, #(imm >> 16), lsl #16
	} else if ( ((~imm) & 0xffff0000) == 0 ) {
		cache_addd( MOVN(dest_reg, ~imm, 0) );              // movn dest_reg, #(~imm)
	} else if ( ((~imm) & 0x0000ffff) == 0 ) {
		cache_addd( MOVN(dest_reg, (~imm) >> 16, 16) );     // movn dest_reg, #(~imm >> 16), lsl #16
	} else {
		cache_addd( MOVZ(dest_reg, imm & 0xffff, 0) );      // movz dest_reg, #(imm & 0xffff)
		cache_addd( MOVK(dest_reg, imm >> 16, 16) );        // movk dest_reg, #(imm >> 16), lsl #16
	}
}

// helper function
static bool gen_mov_memval_to_reg_helper(HostReg dest_reg, uint64_t data, Bitu size, HostReg addr_reg, uint64_t addr_data) {
	switch (size) {
		case 8:
			if (((data & 7) == 0) && (data >= addr_data) && (data < addr_data + 32768)) {
				cache_addd( LDR64_IMM(dest_reg, addr_reg, data - addr_data) );      // ldr dest_reg, [addr_reg, #(data - addr_data)]
				return true;
			} else if ((data < addr_data + 256) && (data >= addr_data - 256)) {
				cache_addd( LDUR64_IMM(dest_reg, addr_reg, data - addr_data) );     // ldur dest_reg, [addr_reg, #(data - addr_data)]
				return true;
			}
			break;
		case 4:
			if (((data & 3) == 0) && (data >= addr_data) && (data < addr_data + 16384)) {
				cache_addd( LDR_IMM(dest_reg, addr_reg, data - addr_data) );        // ldr dest_reg, [addr_reg, #(data - addr_data)]
				return true;
			} else if ((data < addr_data + 256) && (data >= addr_data - 256)) {
				cache_addd( LDUR_IMM(dest_reg, addr_reg, data - addr_data) );       // ldur dest_reg, [addr_reg, #(data - addr_data)]
				return true;
			}
			break;
		case 2:
			if (((data & 1) == 0) && (data >= addr_data) && (data < addr_data + 8192)) {
				cache_addd( LDRH_IMM(dest_reg, addr_reg, data - addr_data) );       // ldrh dest_reg, [addr_reg, #(data - addr_data)]
				return true;
			} else if ((data < addr_data + 256) && (data >= addr_data - 256)) {
				cache_addd( LDURH_IMM(dest_reg, addr_reg, data - addr_data) );      // ldurh dest_reg, [addr_reg, #(data - addr_data)]
				return true;
			}
			break;
		case 1:
			if ((data >= addr_data) && (data < addr_data + 4096)) {
				cache_addd( LDRB_IMM(dest_reg, addr_reg, data - addr_data) );       // ldrb dest_reg, [addr_reg, #(data - addr_data)]
				return true;
			} else if ((data < addr_data) && (data >= addr_data - 256)) {
				cache_addd( LDURB_IMM(dest_reg, addr_reg, data - addr_data) );      // ldurb dest_reg, [addr_reg, #(data - addr_data)]
				return true;
			}
		default:
			break;
	}
	return false;
}

/* PC-relative addressing of DOSBox-X's static data: the code cache is normally mapped next to
 * the binary (dynamic_alloc_common.h), so ADRP (+-4 GB, 4 KB pages) reaches cpu state, the lazy
 * flags, the TLB tables and the rest in one instruction, where a 64-bit constant takes three or
 * four. The page is relative to the executable address of the instruction. */
#define ADRP(reg, pages) (0x90000000 + (reg) + ((((uint32_t)(pages)) & 3) << 29) + (((((uint32_t)(pages)) >> 2) & 0x7ffff) << 5) )

// scratch register for the address of a static variable (not used otherwise by this backend)
#define DRC_ADDR_SCRATCH HOST_x16

// the ADRP page offset from the current code position to target, if in reach
static bool gen_adrp_pages(uint64_t target, int64_t &pages) {
	const int64_t pc_page = (int64_t)(((uint64_t)cache_rwtox(cache.pos)) >> 12);
	pages = (int64_t)(target >> 12) - pc_page;
	return (pages >= -(INT64_C(1) << 20)) && (pages < (INT64_C(1) << 20));
}

// a load or store (unsigned offset form, op: the instruction with offset and registers 0) of size
// bytes at the static address data, through DRC_ADDR_SCRATCH; false when out of ADRP reach
static bool gen_ldst_adrp(uint32_t op, HostReg reg, uint64_t data, Bitu size) {
	int64_t pages;
	if (!gen_adrp_pages(data, pages)) return false;
	const uint32_t lo12 = (uint32_t)(data & 0xfff);
	cache_addd( ADRP(DRC_ADDR_SCRATCH, pages) );                                  // adrp x16, data
	if ((lo12 & (size - 1)) == 0) {
		cache_addd( op + reg + (DRC_ADDR_SCRATCH << 5) + ((lo12 / (uint32_t)size) << 10) );	// ldr/str reg, [x16, #lo12]
	} else {
		cache_addd( ADD_IMM(DRC_ADDR_SCRATCH, DRC_ADDR_SCRATCH, lo12, 0) | 0x80000000 );	// add x16, x16, #lo12
		cache_addd( op + reg + (DRC_ADDR_SCRATCH << 5) );                         // ldr/str reg, [x16]
	}
	return true;
}

// unsigned offset load/store opcodes by size (1, 2, 4, 8)
static uint32_t gen_ldst_op(Bitu size, bool load) {
	switch (size) {
		case 1: return load ? 0x39400000 : 0x39000000;	// ldrb/strb
		case 2: return load ? 0x79400000 : 0x79000000;	// ldrh/strh
		case 4: return load ? 0xb9400000 : 0xb9000000;	// ldr/str (32-bit)
		default: return load ? 0xf9400000 : 0xf9000000;	// ldr/str (64-bit)
	}
}

// helper function
static bool gen_mov_memval_to_reg(HostReg dest_reg, void *data, Bitu size) {
	if (gen_mov_memval_to_reg_helper(dest_reg, (uint64_t)data, size, FC_REGS_ADDR, (uint64_t)&cpu_regs)) return true;
	if (gen_mov_memval_to_reg_helper(dest_reg, (uint64_t)data, size, readdata_addr, (uint64_t)&core_dynrec.readdata)) return true;
	if (gen_mov_memval_to_reg_helper(dest_reg, (uint64_t)data, size, FC_SEGS_ADDR, (uint64_t)&Segs)) return true;
	if (gen_mov_memval_to_reg_helper(dest_reg, (uint64_t)data, size, DRC_LFLAGS_ADDR, (uint64_t)&lflags)) return true;
	if ((size == 1) || (size == 2) || (size == 4) || (size == 8)) {
		if (gen_ldst_adrp(gen_ldst_op(size, true), dest_reg, (uint64_t)data, size)) return true;
	}
	return false;
}

// helper function - move a 64bit constant value into dest_reg
static void gen_mov_qword_to_reg_imm(HostReg dest_reg,uint64_t imm) {
	bool isfirst = true;

	// an address of DOSBox-X's static data (or anything else within +-4 GB of the code):
	// adrp + add instead of three or four movz/movk
	if ((((imm >> 32) & 0xffff) != 0) && (dest_reg != HOST_sp)) {
		int64_t pages;
		if (gen_adrp_pages(imm, pages)) {
			cache_addd( ADRP(dest_reg, pages) );                                      // adrp dest_reg, imm
			if ((imm & 0xfff) != 0) {
				cache_addd( ADD_IMM(dest_reg, dest_reg, (uint32_t)(imm & 0xfff), 0) | 0x80000000 );	// add dest_reg, dest_reg, #lo12
			}
			return;
		}
	}

	if ( (imm & 0xffff) != 0 ) {
		cache_addd( MOVZ64(dest_reg, imm & 0xffff, 0) );                // movz dest_reg, #(imm & 0xffff)
		isfirst = false;
	}
	if ( ((imm >> 16) & 0xffff) != 0 ) {
		if (isfirst) {
			isfirst = false;
			cache_addd( MOVZ64(dest_reg, (imm >> 16) & 0xffff, 16) );   // movz dest_reg, #((imm >> 16) & 0xffff), lsl #16
		} else {
			cache_addd( MOVK64(dest_reg, (imm >> 16) & 0xffff, 16) );   // movk dest_reg, #((imm >> 16) & 0xffff), lsl #16
		}
	}
	if ( ((imm >> 32) & 0xffff) != 0 ) {
		if (isfirst) {
			isfirst = false;
			cache_addd( MOVZ64(dest_reg, (imm >> 32) & 0xffff, 32) );   // movz dest_reg, #((imm >> 32) & 0xffff), lsl #32
		} else {
			cache_addd( MOVK64(dest_reg, (imm >> 32) & 0xffff, 32) );   // movk dest_reg, #((imm >> 32) & 0xffff), lsl #32
		}
	}
	if ( ((imm >> 48) & 0xffff) != 0 ) {
		if (isfirst) {
			isfirst = false;
			cache_addd( MOVZ64(dest_reg, (imm >> 48) & 0xffff, 48) );   // movz dest_reg, #((imm >> 48) & 0xffff), lsl #48
		} else {
			cache_addd( MOVK64(dest_reg, (imm >> 48) & 0xffff, 48) );   // movk dest_reg, #((imm >> 48) & 0xffff), lsl #48
		}
	}
	if (isfirst) {
		cache_addd( MOVZ64(dest_reg, 0, 0) );                           // movz dest_reg, #0
	}
}

// helper function for gen_mov_word_to_reg
static void gen_mov_word_to_reg_helper(HostReg dest_reg,void* data,bool dword,HostReg data_reg) {
	(void)data;
	if (dword) {
		cache_addd( LDR_IMM(dest_reg, data_reg, 0) );       // ldr dest_reg, [data_reg]
	} else {
		cache_addd( LDRH_IMM(dest_reg, data_reg, 0) );      // ldrh dest_reg, [data_reg]
	}
}

// move a 32bit (dword==true) or 16bit (dword==false) value from memory into dest_reg
// 16bit moves may destroy the upper 16bit of the destination register
static void gen_mov_word_to_reg(HostReg dest_reg,void* data,bool dword) {
	if (!gen_mov_memval_to_reg(dest_reg, data, (dword)?4:2)) {
		gen_mov_qword_to_reg_imm(temp1, (uint64_t)data);
		gen_mov_word_to_reg_helper(dest_reg, data, dword, temp1);
	}
}

// move a 16bit constant value into dest_reg
// the upper 16bit of the destination register may be destroyed
static void INLINE gen_mov_word_to_reg_imm(HostReg dest_reg,uint16_t imm) {
	cache_addd( MOVZ(dest_reg, imm, 0) );   // movz dest_reg, #imm
}

// helper function
static bool gen_mov_memval_from_reg_helper(HostReg src_reg, uint64_t data, Bitu size, HostReg addr_reg, uint64_t addr_data) {
	switch (size) {
		case 8:
			if (((data & 7) == 0) && (data >= addr_data) && (data < addr_data + 32768)) {
				cache_addd( STR64_IMM(src_reg, addr_reg, data - addr_data) );       // str src_reg, [addr_reg, #(data - addr_data)]
				return true;
			} else if ((data < addr_data + 256) && (data >= addr_data - 256)) {
				cache_addd( STUR64_IMM(src_reg, addr_reg, data - addr_data) );      // stur src_reg, [addr_reg, #(data - addr_data)]
				return true;
			}
			break;
		case 4:
			if (((data & 3) == 0) && (data >= addr_data) && (data < addr_data + 16384)) {
				cache_addd( STR_IMM(src_reg, addr_reg, data - addr_data) );         // str src_reg, [addr_reg, #(data - addr_data)]
				return true;
			} else if ((data < addr_data + 256) && (data >= addr_data - 256)) {
				cache_addd( STUR_IMM(src_reg, addr_reg, data - addr_data) );        // stur src_reg, [addr_reg, #(data - addr_data)]
				return true;
			}
			break;
		case 2:
			if (((data & 1) == 0) && (data >= addr_data) && (data < addr_data + 8192)) {
				cache_addd( STRH_IMM(src_reg, addr_reg, data - addr_data) );        // strh src_reg, [addr_reg, #(data - addr_data)]
				return true;
			} else if ((data < addr_data + 256) && (data >= addr_data - 256)) {
				cache_addd( STURH_IMM(src_reg, addr_reg, data - addr_data) );       // sturh src_reg, [addr_reg, #(data - addr_data)]
				return true;
			}
			break;
		case 1:
			if ((data >= addr_data) && (data < addr_data + 4096)) {
				cache_addd( STRB_IMM(src_reg, addr_reg, data - addr_data) );        // strb src_reg, [addr_reg, #(data - addr_data)]
				return true;
			} else if ((data < addr_data) && (data >= addr_data - 256)) {
				cache_addd( STURB_IMM(src_reg, addr_reg, data - addr_data) );       // sturb src_reg, [addr_reg, #(data - addr_data)]
				return true;
			}
		default:
			break;
	}
	return false;
}

// helper function
static bool gen_mov_memval_from_reg(HostReg src_reg, void *dest, Bitu size) {
	if (gen_mov_memval_from_reg_helper(src_reg, (uint64_t)dest, size, FC_REGS_ADDR, (uint64_t)&cpu_regs)) return true;
	if (gen_mov_memval_from_reg_helper(src_reg, (uint64_t)dest, size, readdata_addr, (uint64_t)&core_dynrec.readdata)) return true;
	if (gen_mov_memval_from_reg_helper(src_reg, (uint64_t)dest, size, FC_SEGS_ADDR, (uint64_t)&Segs)) return true;
	if (gen_mov_memval_from_reg_helper(src_reg, (uint64_t)dest, size, DRC_LFLAGS_ADDR, (uint64_t)&lflags)) return true;
	if ((size == 1) || (size == 2) || (size == 4) || (size == 8)) {
		if (gen_ldst_adrp(gen_ldst_op(size, false), src_reg, (uint64_t)dest, size)) return true;
	}
	return false;
}

// helper function for gen_mov_word_from_reg
static void gen_mov_word_from_reg_helper(HostReg src_reg,void* dest,bool dword, HostReg data_reg) {
	(void)dest;
	if (dword) {
		cache_addd( STR_IMM(src_reg, data_reg, 0) );        // str src_reg, [data_reg]
	} else {
		cache_addd( STRH_IMM(src_reg, data_reg, 0) );       // strh src_reg, [data_reg]
	}
}

// move 32bit (dword==true) or 16bit (dword==false) of a register into memory
static void gen_mov_word_from_reg(HostReg src_reg,void* dest,bool dword) {
	if (!gen_mov_memval_from_reg(src_reg, dest, (dword)?4:2)) {
		gen_mov_qword_to_reg_imm(temp1, (uint64_t)dest);
		gen_mov_word_from_reg_helper(src_reg, dest, dword, temp1);
	}
}

// move an 8bit value from memory into dest_reg
// the upper 24bit of the destination register can be destroyed
// this function does not use FC_OP1/FC_OP2 as dest_reg as these
// registers might not be directly byte-accessible on some architectures
static void gen_mov_byte_to_reg_low(HostReg dest_reg,void* data) {
	if (!gen_mov_memval_to_reg(dest_reg, data, 1)) {
		gen_mov_qword_to_reg_imm(temp1, (uint64_t)data);
		cache_addd( LDRB_IMM(dest_reg, temp1, 0) );     // ldrb dest_reg, [temp1]
	}
}

// move an 8bit value from memory into dest_reg
// the upper 24bit of the destination register can be destroyed
// this function can use FC_OP1/FC_OP2 as dest_reg which are
// not directly byte-accessible on some architectures
static void INLINE gen_mov_byte_to_reg_low_canuseword(HostReg dest_reg,void* data) {
	gen_mov_byte_to_reg_low(dest_reg, data);
}

// move an 8bit constant value into dest_reg
// the upper 24bit of the destination register can be destroyed
// this function does not use FC_OP1/FC_OP2 as dest_reg as these
// registers might not be directly byte-accessible on some architectures
static void gen_mov_byte_to_reg_low_imm(HostReg dest_reg,uint8_t imm) {
	cache_addd( MOVZ(dest_reg, imm, 0) );   // movz dest_reg, #imm
}

// move an 8bit constant value into dest_reg
// the upper 24bit of the destination register can be destroyed
// this function can use FC_OP1/FC_OP2 as dest_reg which are
// not directly byte-accessible on some architectures
static void INLINE gen_mov_byte_to_reg_low_imm_canuseword(HostReg dest_reg,uint8_t imm) {
	gen_mov_byte_to_reg_low_imm(dest_reg, imm);
}

// move the lowest 8bit of a register into memory
static void gen_mov_byte_from_reg_low(HostReg src_reg,void* dest) {
	if (!gen_mov_memval_from_reg(src_reg, dest, 1)) {
		gen_mov_qword_to_reg_imm(temp1, (uint64_t)dest);
		cache_addd( STRB_IMM(src_reg, temp1, 0) );      // strb src_reg, [temp1]
	}
}



// convert an 8bit word to a 32bit dword
// the register is zero-extended (sign==false) or sign-extended (sign==true)
static void gen_extend_byte(bool sign,HostReg reg) {
	if (sign) {
		cache_addd( SXTB(reg, reg) );      // sxtb reg, reg
	} else {
		cache_addd( UXTB(reg, reg) );      // uxtb reg, reg
	}
}

// convert a 16bit word to a 32bit dword
// the register is zero-extended (sign==false) or sign-extended (sign==true)
static void gen_extend_word(bool sign,HostReg reg) {
	if (sign) {
		cache_addd( SXTH(reg, reg) );      // sxth reg, reg
	} else {
		cache_addd( UXTH(reg, reg) );      // uxth reg, reg
	}
}

#define DRC_HAS_SELECT
// dest_reg=src_reg if cond_reg is not zero (all 32bit)
static void gen_mov_if_nonzero(HostReg dest_reg,HostReg src_reg,HostReg cond_reg) {
	cache_addd( CMP_IMM(cond_reg, 0, 0) );                                                    // cmp cond_reg, #0
	cache_addd( 0x1a801000 + dest_reg + (src_reg << 5) + ((uint32_t)dest_reg << 16) );    // csel dest_reg, src_reg, dest_reg, ne
}

#define DRC_HAS_BSWAP
// swap the bytes of a 32bit register
static void gen_bswap(HostReg reg) {
	cache_addd( 0x5ac00800 + reg + (reg << 5) );      // rev reg, reg
}

// add a 32bit value from memory to a full register
static void gen_add(HostReg reg,void* op) {
	gen_mov_word_to_reg(temp3, op, 1);
	cache_addd( ADD_REG_LSL_IMM(reg, reg, temp3, 0) );      // add reg, reg, temp3
}

/* add the 16-bit value at op to reg (the low 16 bits of the sum are those of the 16-bit
 * addition): a displacement read from the code page at run time (DRC_SMC_DISP) */
#define DRC_SMC_DISP
static void gen_add_word_mem(HostReg reg,void* op) {
	gen_mov_word_to_reg(temp3, op, false);				// ldrh w12, [op]
	cache_addd( ADD_REG_LSL_IMM(reg, reg, temp3, 0) );      // add reg, reg, temp3
}

// add a 32bit constant value to a full register
static void gen_add_imm(HostReg reg,uint32_t imm) {
	uint32_t imm2;

	if(!imm) return;

	imm2 = (uint32_t) (-((int32_t)imm));

	if (imm < 4096) {
		cache_addd( ADD_IMM(reg, reg, imm, 0) );            // add reg, reg, #imm
	} else if ((imm & 0xff000fff) == 0) {
		cache_addd( ADD_IMM(reg, reg, imm >> 12, 12) );     // add reg, reg, #(imm >> 12), lsl #12
	} else if (imm2 < 4096) {
		cache_addd( SUB_IMM(reg, reg, imm2, 0) );           // sub reg, reg, #(-imm)
	} else if ((imm2 & 0xff000fff) == 0) {
		cache_addd( SUB_IMM(reg, reg, imm2 >> 12, 12) );    // sub reg, reg, #(-imm >> 12), lsl #12
	} else if (imm2 < 0x10000) {
		cache_addd( MOVZ(temp2, imm2, 0) );                 // movz temp2, #(-imm)
		cache_addd( SUB_REG_LSL_IMM(reg, reg, temp2, 0) );  // sub reg, reg, temp2
	} else {
		gen_mov_dword_to_reg_imm(temp2, imm);
		cache_addd( ADD_REG_LSL_IMM(reg, reg, temp2, 0) );  // add reg, reg, temp2
	}
}

// and a 32bit constant value with a full register
static void gen_and_imm(HostReg reg,uint32_t imm) {
	uint32_t imm2;

	imm2 = ~imm;
	if(!imm2) return;

	if (!imm) {
		cache_addd( MOVZ(reg, 0, 0) );                          // movz reg, #0
	} else if (imm2 < 0x10000) {
		cache_addd( MOVZ(temp2, imm2, 0) );                     // movz temp2, #(~imm)
		cache_addd( BIC_REG_LSL_IMM(reg, reg, temp2, 0) );      // bic reg, reg, temp2
	} else if ((imm2 & 0xffff) == 0) {
		cache_addd( MOVZ(temp2, imm2 >> 16, 16) );              // movz temp2, #(~imm >> 16), lsl #16
		cache_addd( BIC_REG_LSL_IMM(reg, reg, temp2, 0) );      // bic reg, reg, temp2
	} else {
		gen_mov_dword_to_reg_imm(temp2, imm);
		cache_addd( AND_REG_LSL_IMM(reg, reg, temp2, 0) );      // and reg, reg, temp2
	}
}

// shift right a register by an 8-bit constant
static void gen_shr_imm(HostReg reg,uint8_t imm) {
    cache_addd( LSR64_IMM(reg, reg, imm) );
}


// move a 32bit constant value into memory
static void gen_mov_direct_dword(void* dest,uint32_t imm) {
	gen_mov_dword_to_reg_imm(temp3, imm);
	gen_mov_word_from_reg(temp3, dest, 1);
}

// move an address into memory
static void INLINE gen_mov_direct_ptr(void* dest,DRC_PTR_SIZE_IM imm) {
	gen_mov_qword_to_reg_imm(temp3, imm);
	if (!gen_mov_memval_from_reg(temp3, dest, 8)) {
		gen_mov_qword_to_reg_imm(temp1, (uint64_t)dest);
		cache_addd( STR64_IMM(temp3, temp1, 0) );       // str temp3, [temp1]
	}
}

// the same; FC_RETOP and the function parameter registers keep their values
static void INLINE gen_mov_direct_ptr_keep(void* dest,DRC_PTR_SIZE_IM imm) {
	gen_mov_direct_ptr(dest,imm);
}

// add a 32bit (dword==true) or 16bit (dword==false) constant value to a memory value
static void gen_add_direct_word(void* dest,uint32_t imm,bool dword) {
	if (!dword) imm &= 0xffff;
	if(!imm) return;

	if (!gen_mov_memval_to_reg(temp3, dest, (dword)?4:2)) {
		gen_mov_qword_to_reg_imm(temp1, (uint64_t)dest);
		gen_mov_word_to_reg_helper(temp3, dest, dword, temp1);
	}
	gen_add_imm(temp3, imm);
	if (!gen_mov_memval_from_reg(temp3, dest, (dword)?4:2)) {
		gen_mov_word_from_reg_helper(temp3, dest, dword, temp1);
	}
}

// add an 8bit constant value to a dword memory value
static void gen_add_direct_byte(void* dest,int8_t imm) {
	gen_add_direct_word(dest, (int32_t)imm, 1);
}

// subtract a 32bit (dword==true) or 16bit (dword==false) constant value from a memory value
static void gen_sub_direct_word(void* dest,uint32_t imm,bool dword) {
	uint32_t imm2;

	if (!dword) imm &= 0xffff;
	if(!imm) return;

	if (!gen_mov_memval_to_reg(temp3, dest, (dword)?4:2)) {
		gen_mov_qword_to_reg_imm(temp1, (uint64_t)dest);
		gen_mov_word_to_reg_helper(temp3, dest, dword, temp1);
	}

	imm2 = (uint32_t) (-((int32_t)imm));

	if (imm < 4096) {
		cache_addd( SUB_IMM(temp3, temp3, imm, 0) );            // sub temp3, temp3, #imm
	} else if ((imm & 0xff000fff) == 0) {
		cache_addd( SUB_IMM(temp3, temp3, imm >> 12, 12) );     // sub temp3, temp3, #(imm >> 12), lsl #12
	} else if (imm2 < 4096) {
		cache_addd( ADD_IMM(temp3, temp3, imm2, 0) );           // add temp3, temp3, #(-imm)
	} else if ((imm2 & 0xff000fff) == 0) {
		cache_addd( ADD_IMM(temp3, temp3, imm2 >> 12, 12) );    // add temp3, temp3, #(-imm >> 12), lsl #12
	} else if (imm2 < 0x10000) {
		cache_addd( MOVZ(temp2, imm2, 0) );                     // movz temp2, #(-imm)
		cache_addd( ADD_REG_LSL_IMM(temp3, temp3, temp2, 0) );  // add temp3, temp3, temp2
	} else {
		gen_mov_dword_to_reg_imm(temp2, imm);
		cache_addd( SUB_REG_LSL_IMM(temp3, temp3, temp2, 0) );  // sub temp3, temp3, temp2
	}

	if (!gen_mov_memval_from_reg(temp3, dest, (dword)?4:2)) {
		gen_mov_word_from_reg_helper(temp3, dest, dword, temp1);
	}
}

// subtract an 8bit constant value from a dword memory value
static void gen_sub_direct_byte(void* dest,int8_t imm) {
	gen_sub_direct_word(dest, (int32_t)imm, 1);
}

// effective address calculation, destination is dest_reg
// scale_reg is scaled by scale (scale_reg*(2^scale)) and
// added to dest_reg, then the immediate value is added
static INLINE void gen_lea(HostReg dest_reg,HostReg scale_reg,Bitu scale,Bits imm) {
	cache_addd( ADD_REG_LSL_IMM(dest_reg, dest_reg, scale_reg, scale) );      // add dest_reg, dest_reg, scale_reg, lsl #scale
	gen_add_imm(dest_reg, imm);
}

// effective address calculation, destination is dest_reg
// dest_reg is scaled by scale (dest_reg*(2^scale)),
// then the immediate value is added
static INLINE void gen_lea(HostReg dest_reg,Bitu scale,Bits imm) {
	if (scale) {
		cache_addd( MOV_REG_LSL_IMM(dest_reg, dest_reg, scale) );      // mov dest_reg, dest_reg, lsl #scale
	}
	gen_add_imm(dest_reg, imm);
}

// size in bytes of a function call sequence written by gen_write_call_sequence
#define DRC_CALL_SEQUENCE_SIZE 20

// write a call to func at pos (a pointer into the writable cache mapping).
// The sequence is always 5 instructions so that gen_fill_function_ptr can
// later overwrite it in place. If func is within range of a direct branch from
// the executable address of the final slot, the sequence is
//     nop; nop; nop; nop; bl func
// otherwise the full 64-bit address is materialized:
//     movz/movk/movk/movk temp1, func; blr temp1
// Either way, the call returns to pos+DRC_CALL_SEQUENCE_SIZE.
static void gen_write_call_sequence(uint8_t * pos,uint64_t func) {
	// the bl offset is relative to where the code executes, which differs from
	// pos when the cache is dual-mapped (separate r/w and r/x views)
	const int64_t bl_offset = (int64_t)(func - (uint64_t)cache_rwtox(pos + 16));
	if (((bl_offset & 3) == 0) && (bl_offset >= -(INT64_C(1) << 27)) && (bl_offset < (INT64_C(1) << 27))) {
		*(uint32_t*)pos=NOP;                                            // nop
		*(uint32_t*)(pos+4)=NOP;                                        // nop
		*(uint32_t*)(pos+8)=NOP;                                        // nop
		*(uint32_t*)(pos+12)=NOP;                                       // nop
		*(uint32_t*)(pos+16)=BL_IMM(bl_offset);                         // bl func
	} else {
		*(uint32_t*)pos=MOVZ64(temp1, func & 0xffff, 0);                // movz temp1, #(func & 0xffff)
		*(uint32_t*)(pos+4)=MOVK64(temp1, (func >> 16) & 0xffff, 16);   // movk temp1, #((func >> 16) & 0xffff), lsl #16
		*(uint32_t*)(pos+8)=MOVK64(temp1, (func >> 32) & 0xffff, 32);   // movk temp1, #((func >> 32) & 0xffff), lsl #32
		*(uint32_t*)(pos+12)=MOVK64(temp1, (func >> 48) & 0xffff, 48);  // movk temp1, #((func >> 48) & 0xffff), lsl #48
		*(uint32_t*)(pos+16)=BLR_REG(temp1);                            // blr temp1
	}
}

// generate a call to a parameterless function
template <typename T> static void INLINE gen_call_function_raw(const T func) {
	gen_write_call_sequence(cache.pos, (uint64_t)func);
	cache.pos += DRC_CALL_SEQUENCE_SIZE;
}

// generate a call to a function with paramcount parameters
// note: the parameters are loaded in the architecture specific way
// using the gen_load_param_ functions below
template <typename T> static DRC_PTR_SIZE_IM INLINE gen_call_function_setup(const T func,Bitu paramcount,bool fastcall=false) {
	(void)paramcount;
	(void)fastcall;

    DRC_PTR_SIZE_IM proc_addr = (DRC_PTR_SIZE_IM)cache.pos;
	gen_call_function_raw(func);
	return proc_addr;
}

// load an immediate value as param'th function parameter
static void INLINE gen_load_param_imm(Bitu imm,Bitu param) {
	gen_mov_qword_to_reg_imm(param, imm);
}

// load an address as param'th function parameter
static void INLINE gen_load_param_addr(DRC_PTR_SIZE_IM addr,Bitu param) {
	gen_mov_qword_to_reg_imm(param, addr);
}

// load a host-register as param'th function parameter
static void INLINE gen_load_param_reg(Bitu reg,Bitu param) {
	gen_mov_regs(param, reg);
}

// load a value from memory as param'th function parameter
static void INLINE gen_load_param_mem(Bitu mem,Bitu param) {
	gen_mov_word_to_reg(param, (void *)mem, 1);
}

// jump to an address pointed at by ptr, offset is in imm
static void gen_jmp_ptr(void * ptr,Bits imm=0) {
	if (!gen_mov_memval_to_reg(temp3, ptr, 8)) {
		gen_mov_qword_to_reg_imm(temp1, (uint64_t)ptr);
		cache_addd( LDR64_IMM(temp3, temp1, 0) );     // ldr temp3, [temp1]
	}

	if (((imm & 7) == 0) && (imm >= 0) && (imm < 32768)) {
		cache_addd( LDR64_IMM(temp1, temp3, imm) );                 // ldr temp1, [temp3, #imm]
	} else if ((imm < 256) && (imm >= -256)) {
		cache_addd( LDUR64_IMM(temp1, temp3, imm) );                // ldur temp1, [temp3, #imm]
	} else {
		gen_mov_qword_to_reg_imm(temp2, imm);
		cache_addd( LDR64_REG_LSL_IMM(temp1, temp3, temp2, 0) );    // ldr temp1, [temp3, temp2]
	}

	cache_addd( BR(temp1) );      // br temp1
}

// short conditional jump (+-127 bytes) if register is zero
// the destination is set by gen_fill_branch() later
static DRC_PTR_SIZE_IM gen_create_branch_on_zero(HostReg reg,bool dword) {
	if (dword) {
		cache_addd( CBZ_FWD(reg, 0) );      // cbz reg, j
	} else {
		cache_addd( UXTH(temp1, reg) );     // uxth temp1, reg
		cache_addd( CBZ_FWD(temp1, 0) );    // cbz temp1, j
	}
	return ((DRC_PTR_SIZE_IM)cache.pos-4);
}

// short conditional jump (+-127 bytes) if register is nonzero
// the destination is set by gen_fill_branch() later
static DRC_PTR_SIZE_IM gen_create_branch_on_nonzero(HostReg reg,bool dword) {
	if (dword) {
		cache_addd( CBNZ_FWD(reg, 0) );     // cbnz reg, j
	} else {
		cache_addd( UXTH(temp1, reg) );     // uxth temp1, reg
		cache_addd( CBNZ_FWD(temp1, 0) );   // cbnz temp1, j
	}
	return ((DRC_PTR_SIZE_IM)cache.pos-4);
}

// calculate relative offset and fill it into the location pointed to by data
static void INLINE gen_fill_branch(DRC_PTR_SIZE_IM data) {
#if C_DEBUG
	Bits len=(uint64_t)cache.pos-data;
	if (len<0) len=-len;
	if (len>=0x00100000) LOG_MSG("Big jump %d",(int)len);
#endif
	*(uint32_t*)data=( (*(uint32_t*)data) & 0xff00001f ) | ( ( ((uint64_t)cache.pos - data) << 3 ) & 0x00ffffe0 );
}

// conditional jump if register is nonzero
// for isdword==true the 32bit of the register are tested
// for isdword==false the lowest 8bit of the register are tested
// (one cbnz: the targets, the stubs dyn_fill_blocks puts after the block, are within the
// +-1 MB of imm19; gen_fill_branch_long checks)
static DRC_PTR_SIZE_IM gen_create_branch_long_nonzero(HostReg reg,bool isdword) {
	if (isdword) {
		cache_addd( CBNZ_FWD(reg, 0) );     // cbnz reg, j
	} else {
		cache_addd( 0x72001c1f + ((reg) << 5) );	// tst reg, #0xff
		cache_addd( 0x54000001 );           // b.ne j
	}
	return ((DRC_PTR_SIZE_IM)cache.pos-4);
}

// compare 32bit-register against zero and jump if value less/equal than zero
static DRC_PTR_SIZE_IM gen_create_branch_long_leqzero(HostReg reg) {
	cache_addd( CMP_IMM(reg, 0, 0) );       // cmp reg, #0
	cache_addd( 0x5400000d );               // b.le j
	return ((DRC_PTR_SIZE_IM)cache.pos-4);
}

// this backend supports translating code that can be restarted after a guest
// page fault raised inside a helper (see dyn_pf_safe_call in decoder_basic.h)
#define DRC_PAGING_SAFE

// conditional jump if the byte at flag is nonzero; does not touch FC_RETOP,
// so it can follow a helper call whose return value is still needed
// the destination is set by gen_fill_branch_long() later
static DRC_PTR_SIZE_IM gen_create_branch_long_on_byte_nonzero(void* flag) {
	gen_mov_byte_to_reg_low(temp2, flag);
	return gen_create_branch_long_nonzero(temp2, false);
}

// calculate long relative offset and fill it into the location pointed to by data
static void INLINE gen_fill_branch_long(DRC_PTR_SIZE_IM data) {
	const uint32_t ins=*(uint32_t*)data;
	const int64_t diff=(int64_t)((uint64_t)cache.pos - data);
	if ((ins & 0xfc000000) == 0x14000000) {					// b: imm26
		*(uint32_t*)data=( ins & 0xfc000000 ) | ( (uint32_t)(diff >> 2) & 0x03ffffff );
	} else {								// b.cond, cbz/cbnz: imm19
		if (diff >= (INT64_C(1) << 20) || diff < -(INT64_C(1) << 20)) E_Exit("dynrec: exit branch of %lld bytes",(long long)diff);
		*(uint32_t*)data=( ins & 0xff00001f ) | ( ((uint32_t)(diff >> 2) & 0x7ffff) << 5 );
	}
}

static void gen_run_code(void) {
	uint8_t *pos1, *pos2, *pos3;

	cache_addd( 0xa9ba7bfd );                                           // stp fp, lr, [sp, #-96]!
	cache_addd( 0x910003fd );                                           // mov fp, sp
	cache_addd( STP64_IMM(FC_ADDR, FC_REGS_ADDR, HOST_sp, 16) );        // stp FC_ADDR, FC_REGS_ADDR, [sp, #16]
	cache_addd( STP64_IMM(FC_SEGS_ADDR, readdata_addr, HOST_sp, 32) );  // stp FC_SEGS_ADDR, readdata_addr, [sp, #32]
	cache_addd( STP64_IMM(DRC_TLB_READ, DRC_TLB_WRITE, HOST_sp, 48) );  // stp x23, x24, [sp, #48]
	cache_addd( STP64_IMM(DRC_TLB_WRITEHANDLER, DRC_TLB_READHANDLER, HOST_sp, 64) );  // stp x25, x26, [sp, #64]
	cache_addd( STP64_IMM(DRC_LFLAGS_ADDR, HOST_x28, HOST_sp, 80) );    // stp x27, x28, [sp, #80]
	// the TLB tables of the inline memory accesses (gen_mem_inline) and the dispatch stub
	gen_mov_qword_to_reg_imm(DRC_TLB_READ, (uint64_t)&paging.tlb.read[0]);
	gen_mov_qword_to_reg_imm(DRC_TLB_WRITE, (uint64_t)&paging.tlb.write[0]);
	gen_mov_qword_to_reg_imm(DRC_TLB_WRITEHANDLER, (uint64_t)&paging.tlb.writehandler[0]);
	gen_mov_qword_to_reg_imm(DRC_TLB_READHANDLER, (uint64_t)&paging.tlb.readhandler[0]);
	gen_mov_qword_to_reg_imm(DRC_LFLAGS_ADDR, (uint64_t)&lflags);
#ifdef DRC_FPU_ADDR
	gen_mov_qword_to_reg_imm(DRC_FPU_ADDR, (uint64_t)&fpu);
#endif

	pos1 = cache.pos;
	cache_addd( 0 );
	pos2 = cache.pos;
	cache_addd( 0 );
	pos3 = cache.pos;
	cache_addd( 0 );

	cache_addd( BR(HOST_x0) );			// br x0

	// align cache.pos to 32 bytes
	if ((((Bitu)cache.pos) & 0x1f) != 0) {
		cache.pos = cache.pos + (32 - (((Bitu)cache.pos) & 0x1f));
	}

	*(uint32_t *)pos1 = LDR64_PC(FC_SEGS_ADDR, cache.pos - pos1);   // ldr FC_SEGS_ADDR, [pc, #(&Segs)]
	cache_addq((uint64_t)&Segs);                      // address of "Segs"

	*(uint32_t *)pos2 = LDR64_PC(FC_REGS_ADDR, cache.pos - pos2);   // ldr FC_REGS_ADDR, [pc, #(&cpu_regs)]
	cache_addq((uint64_t)&cpu_regs);                  // address of "cpu_regs"

	*(uint32_t *)pos3 = LDR64_PC(readdata_addr, cache.pos - pos3);  // ldr readdata_addr, [pc, #(&core_dynrec.readdata)]
	cache_addq((uint64_t)&core_dynrec.readdata);      // address of "core_dynrec.readdata"

	// align cache.pos to 32 bytes
	if ((((Bitu)cache.pos) & 0x1f) != 0) {
		cache.pos = cache.pos + (32 - (((Bitu)cache.pos) & 0x1f));
	}
}

// return from a function
static void gen_return_function(void) {
	cache_addd( LDP64_IMM(FC_ADDR, FC_REGS_ADDR, HOST_sp, 16) );        // ldp FC_ADDR, FC_REGS_ADDR, [sp, #16]
	cache_addd( LDP64_IMM(FC_SEGS_ADDR, readdata_addr, HOST_sp, 32) );  // ldp FC_SEGS_ADDR, readdata_addr, [sp, #32]
	cache_addd( LDP64_IMM(DRC_TLB_READ, DRC_TLB_WRITE, HOST_sp, 48) );  // ldp x23, x24, [sp, #48]
	cache_addd( LDP64_IMM(DRC_TLB_WRITEHANDLER, DRC_TLB_READHANDLER, HOST_sp, 64) );  // ldp x25, x26, [sp, #64]
	cache_addd( LDP64_IMM(DRC_LFLAGS_ADDR, HOST_x28, HOST_sp, 80) );    // ldp x27, x28, [sp, #80]
	cache_addd( 0xa8c67bfd );                                           // ldp fp, lr, [sp], #96
	cache_addd( RET );                                                  // ret
}

#ifdef DRC_FLAGS_INVALIDATION

// called when a call to a function can be replaced by a
// call to a simpler function
static void gen_fill_function_ptr(uint8_t * pos,void* fct_ptr,Bitu flags_type) {
#ifdef DRC_FLAGS_INVALIDATION_DCODE
	// try to avoid function calls but rather directly fill in code
	switch (flags_type) {
		case t_ADDb:
		case t_ADDw:
		case t_ADDd:
			*(uint32_t*)pos=NOP;					// nop
			*(uint32_t*)(pos+4)=NOP;				// nop
			*(uint32_t*)(pos+8)=ADD_REG_LSL_IMM(FC_RETOP, HOST_w0, HOST_w1, 0);	// add FC_RETOP, w0, w1
			*(uint32_t*)(pos+12)=NOP;				// nop
			*(uint32_t*)(pos+16)=NOP;				// nop
			break;
		case t_ORb:
		case t_ORw:
		case t_ORd:
			*(uint32_t*)pos=NOP;					// nop
			*(uint32_t*)(pos+4)=NOP;				// nop
			*(uint32_t*)(pos+8)=ORR_REG_LSL_IMM(FC_RETOP, HOST_w0, HOST_w1, 0);	// orr FC_RETOP, w0, w1
			*(uint32_t*)(pos+12)=NOP;				// nop
			*(uint32_t*)(pos+16)=NOP;				// nop
			break;
		case t_ANDb:
		case t_ANDw:
		case t_ANDd:
			*(uint32_t*)pos=NOP;					// nop
			*(uint32_t*)(pos+4)=NOP;				// nop
			*(uint32_t*)(pos+8)=AND_REG_LSL_IMM(FC_RETOP, HOST_w0, HOST_w1, 0);	// and FC_RETOP, w0, w1
			*(uint32_t*)(pos+12)=NOP;				// nop
			*(uint32_t*)(pos+16)=NOP;				// nop
			break;
		case t_SUBb:
		case t_SUBw:
		case t_SUBd:
			*(uint32_t*)pos=NOP;					// nop
			*(uint32_t*)(pos+4)=NOP;				// nop
			*(uint32_t*)(pos+8)=SUB_REG_LSL_IMM(FC_RETOP, HOST_w0, HOST_w1, 0);	// sub FC_RETOP, w0, w1
			*(uint32_t*)(pos+12)=NOP;				// nop
			*(uint32_t*)(pos+16)=NOP;				// nop
			break;
		case t_XORb:
		case t_XORw:
		case t_XORd:
			*(uint32_t*)pos=NOP;					// nop
			*(uint32_t*)(pos+4)=NOP;				// nop
			*(uint32_t*)(pos+8)=EOR_REG_LSL_IMM(FC_RETOP, HOST_w0, HOST_w1, 0);	// eor FC_RETOP, w0, w1
			*(uint32_t*)(pos+12)=NOP;				// nop
			*(uint32_t*)(pos+16)=NOP;				// nop
			break;
		case t_CMPb:
		case t_CMPw:
		case t_CMPd:
		case t_TESTb:
		case t_TESTw:
		case t_TESTd:
			*(uint32_t*)pos=NOP;					// nop
			*(uint32_t*)(pos+4)=NOP;				// nop
			*(uint32_t*)(pos+8)=NOP;				// nop
			*(uint32_t*)(pos+12)=NOP;				// nop
			*(uint32_t*)(pos+16)=NOP;				// nop
			break;
		case t_INCb:
		case t_INCw:
		case t_INCd:
			*(uint32_t*)pos=NOP;					// nop
			*(uint32_t*)(pos+4)=NOP;				// nop
			*(uint32_t*)(pos+8)=ADD_IMM(FC_RETOP, HOST_w0, 1, 0);	// add FC_RETOP, w0, #1
			*(uint32_t*)(pos+12)=NOP;				// nop
			*(uint32_t*)(pos+16)=NOP;				// nop
			break;
		case t_DECb:
		case t_DECw:
		case t_DECd:
			*(uint32_t*)pos=NOP;					// nop
			*(uint32_t*)(pos+4)=NOP;				// nop
			*(uint32_t*)(pos+8)=SUB_IMM(FC_RETOP, HOST_w0, 1, 0);	// sub FC_RETOP, w0, #1
			*(uint32_t*)(pos+12)=NOP;				// nop
			*(uint32_t*)(pos+16)=NOP;				// nop
			break;
		case t_SHLb:
		case t_SHLw:
		case t_SHLd:
			*(uint32_t*)pos=NOP;					// nop
			*(uint32_t*)(pos+4)=NOP;				// nop
			*(uint32_t*)(pos+8)=LSLV(FC_RETOP, HOST_w0, HOST_w1);	// lslv FC_RETOP, w0, w1
			*(uint32_t*)(pos+12)=NOP;				// nop
			*(uint32_t*)(pos+16)=NOP;				// nop
			break;
		case t_SHRb:
			*(uint32_t*)pos=NOP;					// nop
			*(uint32_t*)(pos+4)=UXTB(FC_RETOP, HOST_w0);				// uxtb FC_RETOP, w0
			*(uint32_t*)(pos+8)=NOP;				// nop
			*(uint32_t*)(pos+12)=LSRV(FC_RETOP, FC_RETOP, HOST_w1);	// lsrv FC_RETOP, FC_RETOP, w1
			*(uint32_t*)(pos+16)=NOP;				// nop
			break;
		case t_SHRw:
			*(uint32_t*)pos=NOP;					// nop
			*(uint32_t*)(pos+4)=UXTH(FC_RETOP, HOST_w0);				// uxth FC_RETOP, w0
			*(uint32_t*)(pos+8)=NOP;				// nop
			*(uint32_t*)(pos+12)=LSRV(FC_RETOP, FC_RETOP, HOST_w1);	// lsrv FC_RETOP, FC_RETOP, w1
			*(uint32_t*)(pos+16)=NOP;				// nop
			break;
		case t_SHRd:
			*(uint32_t*)pos=NOP;					// nop
			*(uint32_t*)(pos+4)=NOP;				// nop
			*(uint32_t*)(pos+8)=LSRV(FC_RETOP, HOST_w0, HOST_w1);	// lsrv FC_RETOP, w0, w1
			*(uint32_t*)(pos+12)=NOP;				// nop
			*(uint32_t*)(pos+16)=NOP;				// nop
			break;
		case t_SARb:
			*(uint32_t*)pos=NOP;					// nop
			*(uint32_t*)(pos+4)=SXTB(FC_RETOP, HOST_w0);				// sxtb FC_RETOP, w0
			*(uint32_t*)(pos+8)=NOP;				// nop
			*(uint32_t*)(pos+12)=ASRV(FC_RETOP, FC_RETOP, HOST_w1);	// asrv FC_RETOP, FC_RETOP, w1
			*(uint32_t*)(pos+16)=NOP;				// nop
			break;
		case t_SARw:
			*(uint32_t*)pos=NOP;					// nop
			*(uint32_t*)(pos+4)=SXTH(FC_RETOP, HOST_w0);				// sxth FC_RETOP, w0
			*(uint32_t*)(pos+8)=NOP;				// nop
			*(uint32_t*)(pos+12)=ASRV(FC_RETOP, FC_RETOP, HOST_w1);	// asrv FC_RETOP, FC_RETOP, w1
			*(uint32_t*)(pos+16)=NOP;				// nop
			break;
		case t_SARd:
			*(uint32_t*)pos=NOP;					// nop
			*(uint32_t*)(pos+4)=NOP;				// nop
			*(uint32_t*)(pos+8)=ASRV(FC_RETOP, HOST_w0, HOST_w1);	// asrv FC_RETOP, w0, w1
			*(uint32_t*)(pos+12)=NOP;				// nop
			*(uint32_t*)(pos+16)=NOP;				// nop
			break;
		case t_RORb:
			*(uint32_t*)pos=NOP;					// nop
			*(uint32_t*)(pos+4)=BFI(HOST_w0, HOST_w0, 8, 8);			// bfi w0, w0, 8, 8
			*(uint32_t*)(pos+8)=BFI(HOST_w0, HOST_w0, 16, 16);		// bfi w0, w0, 16, 16
			*(uint32_t*)(pos+12)=RORV(FC_RETOP, HOST_w0, HOST_w1);	// rorv FC_RETOP, w0, w1
			*(uint32_t*)(pos+16)=NOP;				// nop
			break;
		case t_RORw:
			*(uint32_t*)pos=NOP;					// nop
			*(uint32_t*)(pos+4)=BFI(HOST_w0, HOST_w0, 16, 16);		// bfi w0, w0, 16, 16
			*(uint32_t*)(pos+8)=NOP;				// nop
			*(uint32_t*)(pos+12)=RORV(FC_RETOP, HOST_w0, HOST_w1);	// rorv FC_RETOP, w0, w1
			*(uint32_t*)(pos+16)=NOP;				// nop
			break;
		case t_RORd:
			*(uint32_t*)pos=NOP;					// nop
			*(uint32_t*)(pos+4)=NOP;				// nop
			*(uint32_t*)(pos+8)=RORV(FC_RETOP, HOST_w0, HOST_w1);	// rorv FC_RETOP, w0, w1
			*(uint32_t*)(pos+12)=NOP;				// nop
			*(uint32_t*)(pos+16)=NOP;				// nop
			break;
		case t_ROLb:
			*(uint32_t*)pos=MOVZ(HOST_w2, 32, 0);									// movz w2, #32
			*(uint32_t*)(pos+4)=BFI(HOST_w0, HOST_w0, 8, 8);						// bfi w0, w0, 8, 8
			*(uint32_t*)(pos+8)=SUB_REG_LSL_IMM(HOST_w2, HOST_w2, HOST_w1, 0);	// sub w2, w2, w1
			*(uint32_t*)(pos+12)=BFI(HOST_w0, HOST_w0, 16, 16);					// bfi w0, w0, 16, 16
			*(uint32_t*)(pos+16)=RORV(FC_RETOP, HOST_w0, HOST_w2);				// rorv FC_RETOP, w0, w2
			break;
		case t_ROLw:
			*(uint32_t*)pos=MOVZ(HOST_w2, 32, 0);									// movz w2, #32
			*(uint32_t*)(pos+4)=BFI(HOST_w0, HOST_w0, 16, 16);					// bfi w0, w0, 16, 16
			*(uint32_t*)(pos+8)=SUB_REG_LSL_IMM(HOST_w2, HOST_w2, HOST_w1, 0);	// sub w2, w2, w1
			*(uint32_t*)(pos+12)=NOP;				// nop
			*(uint32_t*)(pos+16)=RORV(FC_RETOP, HOST_w0, HOST_w2);				// rorv FC_RETOP, w0, w2
			break;
		case t_ROLd:
			*(uint32_t*)pos=NOP;					// nop
			*(uint32_t*)(pos+4)=MOVZ(HOST_w2, 32, 0);								// movz w2, #32
			*(uint32_t*)(pos+8)=SUB_REG_LSL_IMM(HOST_w2, HOST_w2, HOST_w1, 0);	// sub w2, w2, w1
			*(uint32_t*)(pos+12)=RORV(FC_RETOP, HOST_w0, HOST_w2);				// rorv FC_RETOP, w0, w2
			*(uint32_t*)(pos+16)=NOP;				// nop
			break;
		case t_NEGb:
		case t_NEGw:
		case t_NEGd:
			*(uint32_t*)pos=NOP;					// nop
			*(uint32_t*)(pos+4)=NOP;				// nop
			*(uint32_t*)(pos+8)=SUB_REG_LSL_IMM(FC_RETOP, HOST_wzr, HOST_w0, 0);	// sub FC_RETOP, wzr, w0
			*(uint32_t*)(pos+12)=NOP;				// nop
			*(uint32_t*)(pos+16)=NOP;				// nop
			break;
		case t_DSHLd:
			*(uint32_t*)pos=MOVZ64(HOST_x3, 0x1f, 0);								// movz x3, #0x1f
			*(uint32_t*)(pos+4)=BFI64(HOST_x1, HOST_x0, 32, 32);					// bfi x1, x0, 32, 32
			*(uint32_t*)(pos+8)=AND64_REG_LSL_IMM(HOST_x2, HOST_x2, HOST_x3, 0);	// and x2, x2, x3
			*(uint32_t*)(pos+12)=LSLV64(FC_RETOP, HOST_x1, HOST_x2);				// lslv FC_RETOP, x1, x2
			*(uint32_t*)(pos+16)=LSR64_IMM(FC_RETOP, FC_RETOP, 32);				// lsr FC_RETOP, FC_RETOP, #32
			break;
		case t_DSHRd:
			*(uint32_t*)pos=MOVZ64(HOST_x3, 0x1f, 0);								// movz x3, #0x1f
			*(uint32_t*)(pos+4)=BFI64(HOST_x0, HOST_x1, 32, 32);					// bfi x0, x1, 32, 32
			*(uint32_t*)(pos+8)=AND64_REG_LSL_IMM(HOST_x2, HOST_x2, HOST_x3, 0);	// and x2, x2, x3
			*(uint32_t*)(pos+12)=NOP;												// nop
			*(uint32_t*)(pos+16)=LSRV64(FC_RETOP, HOST_x0, HOST_x2);				// lsrv FC_RETOP, x0, x2
			break;
		case DRC_FT_MULd:
		case DRC_FT_IMULd: {
			// EDX:EAX = EAX * w0 (umull/smull x1, w1, w0)
			const uint32_t eax=(uint32_t)((uint8_t*)&reg_eax-(uint8_t*)&cpu_regs);
			const uint32_t edx=(uint32_t)((uint8_t*)&reg_edx-(uint8_t*)&cpu_regs);
			*(uint32_t*)pos=LDR_IMM(HOST_x1, FC_REGS_ADDR, eax);			// ldr w1, [eax]
			*(uint32_t*)(pos+4)=(flags_type==DRC_FT_MULd ? 0x9ba07c00u : 0x9b207c00u)
				+ HOST_x1 + (HOST_x1 << 5) + (HOST_x0 << 16);			// umull/smull x1, w1, w0
			*(uint32_t*)(pos+8)=STR_IMM(HOST_x1, FC_REGS_ADDR, eax);		// str w1, [eax]
			*(uint32_t*)(pos+12)=LSR64_IMM(HOST_x1, HOST_x1, 32);			// lsr x1, x1, #32
			*(uint32_t*)(pos+16)=STR_IMM(HOST_x1, FC_REGS_ADDR, edx);		// str w1, [edx]
			break;
		}
		case DRC_FT_DIMULd:
			*(uint32_t*)pos=NOP;							// nop
			*(uint32_t*)(pos+4)=NOP;						// nop
			*(uint32_t*)(pos+8)=0x1b007c00u + FC_RETOP + (HOST_x0 << 5) + (HOST_x1 << 16);	// mul FC_RETOP, w0, w1
			*(uint32_t*)(pos+12)=NOP;						// nop
			*(uint32_t*)(pos+16)=NOP;						// nop
			break;
		default:
			// rewrite all 5 words: the original site may be either the bl or the blr form
			gen_write_call_sequence(pos, (uint64_t)fct_ptr);
			break;

	}
#else
	gen_write_call_sequence(pos, (uint64_t)fct_ptr);
#endif
}
#endif

static void cache_block_closing(uint8_t* block_start,Bitu block_size) {
	// block_start points into the writable view of the cache. Invalidate the
	// instruction cache through the view the code executes from, which is a
	// different address when the cache is dual-mapped (r/w + r/x).
	uint8_t *exec_start = (uint8_t*)cache_rwtox(block_start);
#ifdef _MSC_VER
    //flush cache - Win32 API for MSVC
    FlushInstructionCache(GetCurrentProcess(), exec_start, block_size);
#else
	//flush cache - GCC/LLVM builtin
	__builtin___clear_cache((char *)exec_start, (char *)(exec_start+block_size));
#endif
}

static void cache_block_before_close(void) { }

#ifdef DRC_USE_SEGS_ADDR

// mov 16bit value from Segs[index] into dest_reg using FC_SEGS_ADDR (index modulo 2 must be zero)
// 16bit moves may destroy the upper 16bit of the destination register
static void gen_mov_seg16_to_reg(HostReg dest_reg,Bitu index) {
	cache_addd( LDRH_IMM(dest_reg, FC_SEGS_ADDR, index) );      // ldrh dest_reg, [FC_SEGS_ADDR, #index]
}

// mov 32bit value from Segs[index] into dest_reg using FC_SEGS_ADDR (index modulo 4 must be zero)
static void gen_mov_seg32_to_reg(HostReg dest_reg,Bitu index) {
	cache_addd( LDR_IMM(dest_reg, FC_SEGS_ADDR, index) );      // ldr dest_reg, [FC_SEGS_ADDR, #index]
}

// add a 32bit value from Segs[index] to a full register using FC_SEGS_ADDR (index modulo 4 must be zero)
static void gen_add_seg32_to_reg(HostReg reg,Bitu index) {
	cache_addd( LDR_IMM(temp1, FC_SEGS_ADDR, index) );      // ldr temp1, [FC_SEGS_ADDR, #index]
	cache_addd( ADD_REG_LSL_IMM(reg, reg, temp1, 0) );      // add reg, reg, temp1
}

#endif

#ifdef DRC_USE_REGS_ADDR

// mov 16bit value from cpu_regs[index] into dest_reg using FC_REGS_ADDR (index modulo 2 must be zero)
// 16bit moves may destroy the upper 16bit of the destination register
static void gen_mov_regval16_to_reg(HostReg dest_reg,Bitu index) {
	cache_addd( LDRH_IMM(dest_reg, FC_REGS_ADDR, index) );      // ldrh dest_reg, [FC_REGS_ADDR, #index]
}

// mov 32bit value from cpu_regs[index] into dest_reg using FC_REGS_ADDR (index modulo 4 must be zero)
static void gen_mov_regval32_to_reg(HostReg dest_reg,Bitu index) {
	cache_addd( LDR_IMM(dest_reg, FC_REGS_ADDR, index) );      // ldr dest_reg, [FC_REGS_ADDR, #index]
}

// move a 32bit (dword==true) or 16bit (dword==false) value from cpu_regs[index] into dest_reg using FC_REGS_ADDR (if dword==true index modulo 4 must be zero) (if dword==false index modulo 2 must be zero)
// 16bit moves may destroy the upper 16bit of the destination register
static void gen_mov_regword_to_reg(HostReg dest_reg,Bitu index,bool dword) {
	if (dword) {
		cache_addd( LDR_IMM(dest_reg, FC_REGS_ADDR, index) );      // ldr dest_reg, [FC_REGS_ADDR, #index]
	} else {
		cache_addd( LDRH_IMM(dest_reg, FC_REGS_ADDR, index) );      // ldrh dest_reg, [FC_REGS_ADDR, #index]
	}
}

// move an 8bit value from cpu_regs[index]  into dest_reg using FC_REGS_ADDR
// the upper 24bit of the destination register can be destroyed
// this function does not use FC_OP1/FC_OP2 as dest_reg as these
// registers might not be directly byte-accessible on some architectures
static void gen_mov_regbyte_to_reg_low(HostReg dest_reg,Bitu index) {
	cache_addd( LDRB_IMM(dest_reg, FC_REGS_ADDR, index) );      // ldrb dest_reg, [FC_REGS_ADDR, #index]
}

// move an 8bit value from cpu_regs[index]  into dest_reg using FC_REGS_ADDR
// the upper 24bit of the destination register can be destroyed
// this function can use FC_OP1/FC_OP2 as dest_reg which are
// not directly byte-accessible on some architectures
static void gen_mov_regbyte_to_reg_low_canuseword(HostReg dest_reg,Bitu index) {
	cache_addd( LDRB_IMM(dest_reg, FC_REGS_ADDR, index) );      // ldrb dest_reg, [FC_REGS_ADDR, #index]
}


// add a 32bit value from cpu_regs[index] to a full register using FC_REGS_ADDR (index modulo 4 must be zero)
static void gen_add_regval32_to_reg(HostReg reg,Bitu index) {
	cache_addd( LDR_IMM(temp2, FC_REGS_ADDR, index) );      // ldr temp2, [FC_REGS_ADDR, #index]
	cache_addd( ADD_REG_LSL_IMM(reg, reg, temp2, 0) );      // add reg, reg, temp2
}


// move 16bit of register into cpu_regs[index] using FC_REGS_ADDR (index modulo 2 must be zero)
static void gen_mov_regval16_from_reg(HostReg src_reg,Bitu index) {
	cache_addd( STRH_IMM(src_reg, FC_REGS_ADDR, index) );      // strh src_reg, [FC_REGS_ADDR, #index]
}

// move 32bit of register into cpu_regs[index] using FC_REGS_ADDR (index modulo 4 must be zero)
static void gen_mov_regval32_from_reg(HostReg src_reg,Bitu index) {
	cache_addd( STR_IMM(src_reg, FC_REGS_ADDR, index) );      // str src_reg, [FC_REGS_ADDR, #index]
}

// move 32bit (dword==true) or 16bit (dword==false) of a register into cpu_regs[index] using FC_REGS_ADDR (if dword==true index modulo 4 must be zero) (if dword==false index modulo 2 must be zero)
static void gen_mov_regword_from_reg(HostReg src_reg,Bitu index,bool dword) {
	if (dword) {
		cache_addd( STR_IMM(src_reg, FC_REGS_ADDR, index) );      // str src_reg, [FC_REGS_ADDR, #index]
	} else {
		cache_addd( STRH_IMM(src_reg, FC_REGS_ADDR, index) );      // strh src_reg, [FC_REGS_ADDR, #index]
	}
}

// move the lowest 8bit of a register into cpu_regs[index] using FC_REGS_ADDR
static void gen_mov_regbyte_from_reg_low(HostReg src_reg,Bitu index) {
	cache_addd( STRB_IMM(src_reg, FC_REGS_ADDR, index) );      // strb src_reg, [FC_REGS_ADDR, #index]
}

#endif


/* Inline fast path for guest memory accesses (as the x86-64 backend's, see risc_x64.h): the
 * segment limit check of the *_seg_drc helpers and the TLB lookup of the *_checked_drc helpers,
 * done in the generated code. Anything the fast compares cannot decide (a segment that needs the
 * slow limit or type check, an access past the limit or crossing a page, a page without a direct
 * TLB pointer) branches to the slow path, the helper call the decoder emits right after
 * gen_mem_inline. Uses x10-x17 (not x16 for values: the scratch of the static data addressing)
 * and the destination register of a read; the slow path's C call clobbers all of those. The TLB
 * tables are in x23-x26 (gen_run_code). */
#define DRC_INLINE_MEM

#define DRC_IM_NOSEG	0xFFu

#define B_COND(cond) (0x54000000 + (cond) )		// b.cond, offset filled later
#define DRC_CC_EQ 0x0
#define DRC_CC_NE 0x1
#define DRC_CC_CS 0x2
#define DRC_CC_CC 0x3
#define DRC_CC_MI 0x4
#define DRC_CC_PL 0x5
#define DRC_CC_VS 0x6
#define DRC_CC_VC 0x7
#define DRC_CC_HI 0x8
#define DRC_CC_LS 0x9
#define DRC_CC_GE 0xa
#define DRC_CC_LT 0xb
#define DRC_CC_GT 0xc
#define DRC_CC_LE 0xd
#define CBZ64(reg) (0xb4000000 + (reg) )			// cbz xreg, offset filled later
#define CBNZ64(reg) (0xb5000000 + (reg) )
#define CBZ32(reg) (0x34000000 + (reg) )
#define CBNZ32(reg) (0x35000000 + (reg) )
#define TBZ(reg, bit) (0x36000000 + (reg) + ((bit) << 19) )	// tbz wreg, #bit (bit < 32), offset filled later
#define TBNZ(reg, bit) (0x37000000 + (reg) + ((bit) << 19) )
#define ADDS_IMM(dst, src, imm) (0x31000000 + (dst) + ((src) << 5) + ((imm) << 10) )
#define CMP_REG(src1, src2) (0x6b00001f + ((src1) << 5) + ((src2) << 16) )
#define CMP64_REG(src1, src2) (0xeb00001f + ((src1) << 5) + ((src2) << 16) )
#define ADD64_REG(dst, src1, src2) (0x8b000000 + (dst) + ((src1) << 5) + ((src2) << 16) )
#define ADD64_IMM(dst, src, imm) (0x91000000 + (dst) + ((src) << 5) + ((imm) << 10) )
#define ADD64_IMM_LSL12(dst, src, imm) (0x91400000 + (dst) + ((src) << 5) + ((imm) << 10) )
#define ADD64_REG_UXTW_LSL(dst, src1, src2, sh) (0x8b204000 + (dst) + ((src1) << 5) + ((src2) << 16) + ((sh) << 10) )	// add xd, xn, wm, uxtw #sh
// load/store with a 32-bit index register zero extended (uxtw), no scaling
#define LDRB_UXTW(reg, base, idx) (0x38604800 + (reg) + ((base) << 5) + ((idx) << 16) )
#define LDRH_UXTW(reg, base, idx) (0x78604800 + (reg) + ((base) << 5) + ((idx) << 16) )
#define LDR_UXTW(reg, base, idx) (0xb8604800 + (reg) + ((base) << 5) + ((idx) << 16) )
#define STRB_UXTW(reg, base, idx) (0x38204800 + (reg) + ((base) << 5) + ((idx) << 16) )
#define STRH_UXTW(reg, base, idx) (0x78204800 + (reg) + ((base) << 5) + ((idx) << 16) )
#define STR_UXTW(reg, base, idx) (0xb8204800 + (reg) + ((base) << 5) + ((idx) << 16) )
// tst wreg, #3
#define TST_IMM3(reg) (0x7200041f + ((reg) << 5) )

// a list of forward branches to the same place (the slow path), filled by gen_im_fill_all
struct DrcInlineMemFix {
	uint8_t* pos[16];
	unsigned int count = 0;
};

// fill the forward branch (b, b.cond, cbz/cbnz or tbz/tbnz) at pos to go to cache.pos
static void gen_im_patch(uint8_t* pos) {
	const int64_t diff = (int64_t)(cache.pos - pos);
	uint32_t ins = *(uint32_t*)pos;
	if ((ins & 0xfc000000) == 0x14000000) {				// b
		ins = (ins & 0xfc000000) | (uint32_t)((diff >> 2) & 0x03ffffff);
	} else if ((ins & 0x7e000000) == 0x36000000) {			// tbz/tbnz: imm14
		if (diff >= (1 << 15)) E_Exit("dynrec inline memory access: tbz of %d bytes",(int)diff);
		ins = (ins & 0xfff8001f) | (uint32_t)(((diff >> 2) & 0x3fff) << 5);
	} else {								// b.cond, cbz/cbnz: imm19
		ins = (ins & 0xff00001f) | (uint32_t)(((diff >> 2) & 0x7ffff) << 5);
	}
	*(uint32_t*)pos = ins;
}

static void gen_im_fill(uint8_t* pos) {
	gen_im_patch(pos);
}

// emit a branch (opcode with a zero offset) to the slow path, filled by gen_im_fill_all
static void gen_im_jcc(DrcInlineMemFix& fix, uint32_t op) {
	if (fix.count >= 16) E_Exit("dynrec inline memory access: too many branches");
	fix.pos[fix.count++] = cache.pos;
	cache_addd( op );
}

static void gen_im_fill_all(DrcInlineMemFix& fix) {
	for (unsigned int i=0;i<fix.count;i++) gen_im_patch(fix.pos[i]);
}

// emit "b" with the offset filled later (gen_im_fill), returns its position
static uint8_t* gen_im_b(void) {
	uint8_t* pos = cache.pos;
	cache_addd( 0x14000000 );
	return pos;
}

// load size (1, 2, 4, 8) bytes of static data into reg (zero extended); may use x16
static void gen_im_ld(HostReg reg, const void* data, Bitu size) {
	if (gen_mov_memval_to_reg(reg, (void*)data, size)) return;
	gen_mov_qword_to_reg_imm(DRC_ADDR_SCRATCH, (uint64_t)data);
	cache_addd( gen_ldst_op(size, true) + reg + (DRC_ADDR_SCRATCH << 5) );
}

// store size bytes of reg into static data; may use x16
static void gen_im_st(HostReg reg, const void* data, Bitu size) {
	if (gen_mov_memval_from_reg(reg, (void*)data, size)) return;
	gen_mov_qword_to_reg_imm(DRC_ADDR_SCRATCH, (uint64_t)data);
	cache_addd( gen_ldst_op(size, false) + reg + (DRC_ADDR_SCRATCH << 5) );
}

// a vector register (v0-v31) as the register of a load or store: gen_im_ldst_uxtw, gen_fpu_ldst
#define DRC_V(n)	((HostReg)(64u + (n)))

/* load or store reg (4, 8 or 16 bytes for a vector register, 1, 2 or 4 bytes for a general one), base plus the
 * 32-bit register idx, zero extended. Loads clear the rest of the register */
static void gen_im_ldst_uxtw(bool write,HostReg reg,HostReg base,HostReg idx,unsigned int size) {
	uint32_t op;
	if (reg >= DRC_V(0)) {
		reg &= 31;
		op = (size==4) ? 0xbc604800 : (size==8 ? 0xfc604800 : 0x3ce04800);	// ldr s/d/q, [xn, wm, uxtw]
		if (write) op -= 0x00400000;
	}
	else if (size==1) op = write ? STRB_UXTW(0,0,0) : LDRB_UXTW(0,0,0);
	else if (size==2) op = write ? STRH_UXTW(0,0,0) : LDRH_UXTW(0,0,0);
	else op = write ? STR_UXTW(0,0,0) : LDR_UXTW(0,0,0);
	cache_addd( op + reg + (base << 5) + (idx << 16) );
}

/* A write to a page without a direct pointer (x10 the page number, addr the linear address):
 * when the page is a dynrec code page (TLB write handler with the CodePageHandlerDynRec vtable)
 * that can take writes directly (fast_write) and no translated code covers the bytes written
 * (write_map), store into the page memory. With direct, another handler with a direct_write
 * function (PageHandler) gets called with it (a C call: only where the slow path's call could
 * be instead, the caller-saved registers are not kept). Else branch to the slow path, the
 * handler call. Uses x10-x12, x15-x17. */
static void gen_im_codepage_write(DrcInlineMemFix& fix,HostReg addr,HostReg reg,unsigned int size,bool direct=false) {
	drc_codepage_layout_init();
	cache_addd( LDR64_REG_LSL_IMM(temp3, DRC_TLB_WRITEHANDLER, temp1, 1) );	// ldr x12, [x25, x10, lsl #3]: the handler
	cache_addd( LDR64_IMM(HOST_x17, temp3, 0) );					// ldr x17, [x12]: its vtable
	gen_mov_qword_to_reg_imm(DRC_ADDR_SCRATCH, drc_codepage_layout.vptr);		// x16 = CodePageHandlerDynRec vtable
	cache_addd( CMP64_REG(HOST_x17, DRC_ADDR_SCRATCH) );			// cmp x17, x16
	uint8_t* other=nullptr;
	if (direct) {
		other = cache.pos;
		cache_addd( B_COND(DRC_CC_NE) );				// b.ne other: another handler
	} else gen_im_jcc(fix, B_COND(DRC_CC_NE));				// b.ne slow: another handler
	cache_addd( LDR64_IMM(HOST_x17, temp3, (uint32_t)drc_codepage_layout.fast_write) );	// ldr x17, [x12, #fast_write]
	gen_im_jcc(fix, CBZ64(HOST_x17));					// cbz x17, slow
	cache_addd( UBFM(temp1, addr, 0, 11) );					// ubfx w10, addr, #0, #12: offset in the page
	cache_addd( ADD64_REG(temp3, temp3, temp1) );				// add x12, x12, x10
	uint32_t wm = (uint32_t)drc_codepage_layout.write_map;
	if (wm >= 4096) {
		cache_addd( ADD64_IMM_LSL12(temp3, temp3, wm >> 12) );		// add x12, x12, #(write_map & ~0xfff)
		wm &= 0xfff;
	}
	if (wm) cache_addd( ADD64_IMM(temp3, temp3, wm) );			// add x12, x12, #write_map
	if (size>=8) {
		if (size==8) cache_addd( LDR64_IMM(temp3, temp3, 0) );		// ldr x12, [x12]: write_map bytes
		else {
			cache_addd( LDP64_IMM(temp3, HOST_x15, temp3, 0) );	// ldp x12, x15, [x12]
			cache_addd( ORR_REG_LSL_IMM(temp3, temp3, HOST_x15, 0) | 0x80000000 );	// orr x12, x12, x15
		}
		gen_im_jcc(fix, CBNZ64(temp3));					// cbnz x12, slow: translated code there
	} else {
		if (size==1) cache_addd( LDRB_IMM(temp3, temp3, 0) );		// ldrb/ldrh/ldr w12, [x12]: write_map bytes
		else if (size==2) cache_addd( LDRH_IMM(temp3, temp3, 0) );
		else cache_addd( LDR_IMM(temp3, temp3, 0) );
		gen_im_jcc(fix, CBNZ32(temp3));					// cbnz w12, slow: translated code there
	}
	gen_im_ldst_uxtw(true, reg, HOST_x17, temp1, size);			// str reg, [x17, w10, uxtw]
	if (other) {
		uint8_t* over = gen_im_b();					// b over the direct write call
		gen_im_patch(other);
		const unsigned int i = (size==1) ? 0u : (size==2 ? 1u : 2u);
		cache_addd( LDR64_IMM(HOST_x17, temp3, (uint32_t)drc_codepage_layout.direct_write + 8u*i) );	// ldr x17, [x12, #direct_write[i]]
		gen_im_jcc(fix, CBZ64(HOST_x17));				// cbz x17, slow: none
		gen_mov_regs(HOST_x15, reg);					// mov w15, reg
		gen_mov_regs(FC_OP1, addr);					// mov w0, addr
		gen_mov_regs(FC_OP2, HOST_x15);					// mov w1, w15
		cache_addd( 0xd63f0000 + (HOST_x17 << 5) );			// blr x17
		gen_im_patch(over);
	}
}

/* The page and TLB part of the fast path: the size byte access at the linear address in addr
 * (32 bits), a read into reg (zero extended) or a write of reg; branches to the slow path go
 * into fix (a page crossing into crossfix when given). rmw (reads only): the page must also
 * have a direct write pointer, so the write that follows cannot fault (the read-modify-write
 * reads, see dynrec_rmw_unwritable). direct_call: a write may call the handler's direct_write
 * (gen_im_codepage_write). With cold (writes), a page without a direct pointer branches to
 * *cold, where the caller puts gen_im_codepage_write (gen_im_cold_write) after the fast path.
 * Uses x10, x11, and for writes x12, x15-x17. */
static void gen_im_tlb_access(DrcInlineMemFix& fix,HostReg addr,HostReg reg,unsigned int size,bool write,bool rmw=false,DrcInlineMemFix* crossfix=nullptr,bool direct_call=false,uint8_t** cold=nullptr) {
	if (size>1) {
		cache_addd( UBFM(temp1, addr, 0, 11) );				// ubfx w10, addr, #0, #12
		cache_addd( CMP_IMM(temp1, 0x1000u-size, 0) );			// cmp w10, #(0x1000-size)
		gen_im_jcc(crossfix ? *crossfix : fix, B_COND(DRC_CC_HI));	// b.hi slow: crosses the page
	}
	cache_addd( UBFM(temp1, addr, 12, 31) );				// lsr w10, addr, #12: the page
	if (rmw && !write) {
		cache_addd( LDR64_REG_LSL_IMM(temp2, DRC_TLB_WRITE, temp1, 1) );	// ldr x11, [x24, x10, lsl #3]
		gen_im_jcc(fix, CBZ64(temp2));					// cbz x11, slow: the write could fault
	}
	cache_addd( LDR64_REG_LSL_IMM(temp2, write ? DRC_TLB_WRITE : DRC_TLB_READ, temp1, 1) );	// ldr x11, [x23/x24, x10, lsl #3]
	uint8_t* direct=nullptr;
	uint8_t* stored=nullptr;
	if (write && cold) {
		*cold = cache.pos;
		cache_addd( CBZ64(temp2) );					// cbz x11, cold: no direct pointer
		gen_im_ldst_uxtw(true, reg, temp2, addr, size);			// str reg, [x11, addr, uxtw]
	} else if (write) {
		direct = cache.pos;
		cache_addd( CBNZ64(temp2) );					// cbnz x11, direct
		gen_im_codepage_write(fix, addr, reg, size, direct_call);
		stored = gen_im_b();						// b over the direct access
		gen_im_patch(direct);
		gen_im_ldst_uxtw(true, reg, temp2, addr, size);			// str reg, [x11, addr, uxtw]
		gen_im_patch(stored);
	} else {
		gen_im_jcc(fix, CBZ64(temp2));					// cbz x11, slow: no direct pointer
		gen_im_ldst_uxtw(false, reg, temp2, addr, size);		// ldr reg, [x11, addr, uxtw]
	}
}

// the segment check part: the offset of the size byte access at the linear address in addr
// through segment seg must be within the limit of a Segs_fast segment that allows the access.
// With flat, a flat segment (SEGS_FAST_FLAT) skips the limit compare: *flat is that branch, to
// be filled where the check is done; only for an access that goes to the slow path when it
// crosses a page, as one wrapping past 4 GB does. Uses x14, x15, x16.
static void gen_im_seg_check(DrcInlineMemFix& fix,HostReg addr,unsigned int size,bool write,unsigned int seg,uint8_t** flat=nullptr) {
	gen_im_ld(HOST_x15, &Segs_fast[seg], 1);				// ldrb w15, [Segs_fast+seg]
	gen_im_jcc(fix, TBZ(HOST_x15, write ? 1 : 0));				// tbz w15, #read 0 / write 1, slow
	if (flat) {
		*flat = cache.pos;
		cache_addd( TBNZ(HOST_x15, 2) );				// tbnz w15, #2, checked: flat
	}
	gen_im_ld(HOST_x15, &Segs.phys[seg], 4);				// ldr w15, [Segs.phys+seg]
	cache_addd( SUB_REG_LSL_IMM(HOST_x14, addr, HOST_x15, 0) );		// sub w14, addr, w15: the offset
	if (size>1) {
		cache_addd( ADDS_IMM(HOST_x14, HOST_x14, size-1) );		// adds w14, w14, #(size-1)
		gen_im_jcc(fix, B_COND(DRC_CC_CS));				// b.cs slow: past FFFFFFFFh
	}
	gen_im_ld(HOST_x15, &Segs.limit[seg], 4);				// ldr w15, [Segs.limit+seg]
	cache_addd( CMP_REG(HOST_x14, HOST_x15) );				// cmp w14, w15
	gen_im_jcc(fix, B_COND(DRC_CC_HI));					// b.hi slow
}

#ifdef DRC_FPU_ADDR
/* MMX and SSE instructions are translated to NEON (dyn_media_neon.h). Not if long double has 80 bits: the FPU code
 * keeps the registers in another way then */
#if !defined(HAS_LONG_DOUBLE)
#define DRC_MEDIA_NEON
#endif

// load or store size (2, 4, 8, for a vector register 4, 8, 16) bytes in fpu
static void gen_fpu_ldst(bool load,HostReg reg,const void* data,unsigned int size) {
	const uint32_t off = (uint32_t)((const uint8_t*)data - (const uint8_t*)&fpu);
	uint32_t op;		// ldr/str with an unsigned offset in units of size
	if (reg >= DRC_V(0)) {
		reg &= 31;
		op = (size==4) ? 0xbd000000 : (size==8 ? 0xfd000000 : 0x3d800000);
		if (load) op += 0x00400000;
	}
	else op = gen_ldst_op(size, load);
	if (off < 256) cache_addd( (op & ~0x01000000u) + reg + (DRC_FPU_ADDR << 5) + (off << 12) );	// ldur/stur
	else {
		if ((off % size) || off/size >= 4096) E_Exit("dynrec: offset %u in fpu",(unsigned int)off);
		cache_addd( op + reg + (DRC_FPU_ADDR << 5) + ((off/size) << 10) );
	}
}
#endif

// emit "b target" (a position already emitted)
static void gen_im_b_to(const uint8_t* target) {
	cache_addd( 0x14000000 | (uint32_t)(((target - cache.pos) >> 2) & 0x03ffffff) );
}

/* the write to a page without a direct pointer that gen_im_tlb_access branched to (cold) away
 * from the fast path: gen_im_codepage_write, then on to done, the branch over the slow path */
static void gen_im_cold_write(uint8_t* cold,const uint8_t* done,DrcInlineMemFix& fix,HostReg addr,HostReg reg,unsigned int size) {
	gen_im_patch(cold);
	gen_im_codepage_write(fix, addr, reg, size, true);
	gen_im_b_to(done);							// b done
}

/* Emit the fast path of a size byte access at the 32-bit linear address in addr: a read into
 * reg (zero extended like gen_mov_*_to_reg) or a write of reg. seg is the segment register to
 * check the limit of, or DRC_IM_NOSEG. Returns the branch over the slow path that follows, to
 * be filled with gen_im_fill after it. With tlbfix (and a seg), the branches taken after the
 * segment check passed (page crossing, no direct pointer) go there instead, for the caller to
 * fill (DRC_INLINE_MEM_TLBFIX: the slow path then need not check the limit again). */
#define DRC_INLINE_MEM_TLBFIX
static uint8_t* gen_mem_inline(HostReg addr,HostReg reg,unsigned int size,bool write,unsigned int seg,bool rmw=false,DrcInlineMemFix* tlbfix=nullptr) {
	DrcInlineMemFix fix;
	if (seg==DRC_IM_NOSEG) {
		uint8_t* cold=nullptr;
		gen_im_tlb_access(fix, addr, reg, size, write, rmw, &fix, true, write ? &cold : nullptr);
		uint8_t* done = gen_im_b();					// b over the slow path
		if (cold) gen_im_cold_write(cold, done, fix, addr, reg, size);
		gen_im_fill_all(fix);
		return done;
	}
	/* a flat segment that allows the access falls through to the TLB access; the others branch
	 * to the limit check after it, which branches back. A page crossing goes to the full check:
	 * flat skipped the wrap past 4 GB. */
	gen_im_ld(HOST_x15, &Segs_fast[seg], 1);				// ldrb w15, [Segs_fast+seg]
	uint8_t* check = cache.pos;
	cache_addd( TBZ(HOST_x15, write ? SEGS_FAST_FLAT_WRITE_BIT : SEGS_FAST_FLAT_READ_BIT) );	// tbz w15, #flat r/w, check
	uint8_t* const access = cache.pos;
	uint8_t* cold=nullptr;
	DrcInlineMemFix& tfix = tlbfix ? *tlbfix : fix;
	gen_im_tlb_access(tfix, addr, reg, size, write, rmw, &fix, true, write ? &cold : nullptr);
	uint8_t* done = gen_im_b();						// b over the slow path
	gen_im_patch(check);
	gen_im_seg_check(fix, addr, size, write, seg);
	gen_im_b_to(access);							// b access
	if (cold) gen_im_cold_write(cold, done, tfix, addr, reg, size);
	gen_im_fill_all(fix);
	return done;
}

/* The segment limit check alone of a size byte operand (up to 108, the FPU's) at the 32-bit
 * linear address in addr through segment seg, for an expand-up Segs_fast segment whose type
 * allows the access: returns the branch over the C check that follows (fill with gen_im_fill
 * after it); the other cases fall into the C check. Uses x14-x16. */
static uint8_t* gen_seg_limit_inline(HostReg addr,unsigned int size,bool write,unsigned int seg) {
	DrcInlineMemFix fix;
	gen_im_seg_check(fix, addr, size, write, seg);
	uint8_t* done = gen_im_b();						// b over the C check
	gen_im_fill_all(fix);
	return done;
}

/* The segment limit check of a MOVS/LODS/STOS (dynrec_string_slow, info as there) for the common
 * cases: no REP (one access at (E)SI/(E)DI), or REP with DF=0 (count accesses upwards). When every
 * access is inside the limit of a Segs_fast segment, FC_RETOP=0 and a branch over the C call that
 * follows (returned, to be filled with gen_im_fill after it); else the C call decides.
 * Uses x13-x16 and FC_RETOP. */
static uint8_t* gen_string_limit_inline(uint32_t info) {
	DrcInlineMemFix fix;
	const bool big=(info & 0x100u)!=0;
	const bool rep=(info & 0x80u)!=0;
	const unsigned int size=(info >> 4u) & 7u;
	const unsigned int shift=(size==4) ? 2u : (size==2 ? 1u : 0u);
	uint8_t* zero_count=nullptr;

	if (rep) {
		gen_im_ld(HOST_x13, &cpu.direction, 4);				// ldr w13, [cpu.direction]
		cache_addd( CMP_IMM(HOST_x13, 0, 0) );				// cmp w13, #0
		gen_im_jcc(fix, B_COND(DRC_CC_LE));				// b.le C: DF=1
		gen_im_ld(HOST_x13, &reg_ecx, big ? 4 : 2);			// ldr w13 / ldrh w13, [ecx]
		zero_count = cache.pos;
		cache_addd( CBZ32(HOST_x13) );					// cbz w13, ok: nothing is accessed
	}
	for (unsigned int pass=0;pass<2;pass++) {
		unsigned int seg;
		const void* index_reg;
		unsigned int need_bit;
		if (pass==0) {
			if ((info & 7u)==7u) continue;
			seg=info & 7u; index_reg=&reg_esi; need_bit=0;
		} else {
			if (!(info & 8u)) continue;
			seg=es; index_reg=&reg_edi; need_bit=(info & 0x200u) ? 0 : 1;	// bit 9: ES only read
		}
		gen_im_ld(HOST_x15, &Segs_fast[seg], 1);			// ldrb w15, [Segs_fast+seg]
		gen_im_jcc(fix, TBZ(HOST_x15, need_bit));			// tbz w15, #need, C
		gen_im_ld(HOST_x14, index_reg, big ? 4 : 2);			// ldr w14 / ldrh w14, [esi/edi]: 64-bit zero extended
		if (rep) {
			cache_addd( ADD64_REG_UXTW_LSL(HOST_x14, HOST_x14, HOST_x13, shift) );	// add x14, x14, w13, uxtw #shift
			cache_addd( 0xd1000400 + HOST_x14 + (HOST_x14 << 5) );		// sub x14, x14, #1
		} else if (size>1) {
			cache_addd( ADD64_IMM(HOST_x14, HOST_x14, size-1) );		// add x14, x14, #(size-1)
		}
		if (!big) {
			gen_mov_dword_to_reg_imm(HOST_x15, 0xffff);			// mov w15, #0xffff
			cache_addd( CMP64_REG(HOST_x14, HOST_x15) );			// cmp x14, x15
			gen_im_jcc(fix, B_COND(DRC_CC_HI));				// b.hi C: wraps or crosses the 64 KB end
		}
		gen_im_ld(HOST_x15, &Segs.limit[seg], 4);			// ldr w15, [Segs.limit+seg]
		cache_addd( CMP64_REG(HOST_x14, HOST_x15) );			// cmp x14, x15
		gen_im_jcc(fix, B_COND(DRC_CC_HI));				// b.hi C
	}
	if (zero_count) gen_im_patch(zero_count);
	cache_addd( MOVZ(FC_RETOP, 0, 0) );					// mov w0, #0
	uint8_t* done = gen_im_b();						// b over the C call
	gen_im_fill_all(fix);
	return done;
}

/* Fast path of PUSH (size bytes of val) and POP (into FC_RETOP, zero extended) through SS:ESP,
 * the work of dynrec_push_* / dynrec_pop_*: the new ESP from cpu.stack.mask/notmask at run
 * time, the expand-up SS limit check, the TLB access, then ESP. A stack the fast compare cannot
 * decide (expand-down, past the limit), a page crossing or a page without a direct pointer go
 * to the slow path, the C call that follows. Returns the branch over it.
 * Uses x10-x17 (x13: the new ESP, x14: the offset, x15: the linear address). */
static uint8_t* gen_stack_inline(bool push,unsigned int size,HostReg val) {
	DrcInlineMemFix fix;
	const HostReg e=HOST_x13;						// the new ESP
	const HostReg off=HOST_x14;						// the offset of the access
	const HostReg lin=HOST_x15;

	gen_im_ld(e, &reg_esp, 4);						// ldr w13, [reg_esp]
	gen_im_ld(HOST_x17, &cpu.stack.mask, 4);				// ldr w17, [mask]
	gen_im_ld(temp3, &cpu.stack.notmask, 4);				// ldr w12, [notmask]
	if (push) {
		cache_addd( SUB_IMM(off, e, size, 0) );				// sub w14, w13, #size
		cache_addd( AND_REG_LSL_IMM(off, off, HOST_x17, 0) );		// and w14, w14, w17: offset of the push
		cache_addd( AND_REG_LSL_IMM(e, e, temp3, 0) );			// and w13, w13, w12
		cache_addd( ORR_REG_LSL_IMM(e, e, off, 0) );			// orr w13, w13, w14: the new ESP
	} else {
		cache_addd( ADD_IMM(lin, e, size, 0) );				// add w15, w13, #size
		cache_addd( AND_REG_LSL_IMM(lin, lin, HOST_x17, 0) );		// and w15, w15, w17
		cache_addd( AND_REG_LSL_IMM(off, e, HOST_x17, 0) );		// and w14, w13, w17: offset of the pop
		cache_addd( AND_REG_LSL_IMM(e, e, temp3, 0) );			// and w13, w13, w12
		cache_addd( ORR_REG_LSL_IMM(e, e, lin, 0) );			// orr w13, w13, w15: the new ESP
	}
	/* a flat SS that allows the access: the offset is the linear address, and a page crossing
	 * (a wrap past 4 GB is one) goes to the slow path; others branch to the check after the fast
	 * path, which branches back */
	gen_im_ld(lin, &Segs_fast[ss], 1);					// ldrb w15, [Segs_fast+ss]
	uint8_t* check = cache.pos;
	cache_addd( TBZ(lin, push ? SEGS_FAST_FLAT_WRITE_BIT : SEGS_FAST_FLAT_READ_BIT) );	// tbz w15, #flat r/w, check
	cache_addd( MOV_REG_LSL_IMM(lin, off, 0) );			// mov w15, w14: linear
	uint8_t* const access = cache.pos;
	uint8_t* cold=nullptr;
	gen_im_tlb_access(fix, lin, push ? val : (HostReg)FC_RETOP, size, push, false, nullptr, false, push ? &cold : nullptr);
	gen_im_st(e, &reg_esp, 4);						// str w13, [reg_esp]
	uint8_t* done = gen_im_b();						// b over the slow path

	gen_im_patch(check);
	cache_addd( TST_IMM3(lin) );						// tst w15, #3: expand-up
	gen_im_jcc(fix, B_COND(DRC_CC_EQ));					// b.eq slow
	cache_addd( ADDS_IMM(lin, off, size-1) );				// adds w15, w14, #(size-1)
	gen_im_jcc(fix, B_COND(DRC_CC_CS));					// b.cs slow
	gen_im_ld(HOST_x17, &Segs.limit[ss], 4);				// ldr w17, [Segs.limit+ss]
	cache_addd( CMP_REG(lin, HOST_x17) );					// cmp w15, w17
	gen_im_jcc(fix, B_COND(DRC_CC_HI));					// b.hi slow
	gen_im_ld(HOST_x17, &Segs.phys[ss], 4);				// ldr w17, [Segs.phys+ss]
	cache_addd( ADD_REG_LSL_IMM(lin, off, HOST_x17, 0) );			// add w15, w14, w17: linear
	gen_im_b_to(access);							// b access
	if (cold) {
		gen_im_patch(cold);
		gen_im_codepage_write(fix, lin, val, size, false);
		gen_im_st(e, &reg_esp, 4);					// str w13, [reg_esp]
		gen_im_b_to(done);						// b done
	}
	gen_im_fill_all(fix);
	return done;
}


/* Inline condition for Jcc and LOOPE/LOOPNE (cc is the x86 condition code, BR_* order) when
 * lflags.type is ftype, the type of the block's last flag-setting instruction: the operation
 * is redone on the host from the lazy flag operands and CSET gives the result in FC_RETOP.
 * Any other type at run time goes to the slow path, the C getter call that follows.
 * Byte and word operations run in the top bits of a 32-bit register (operands shifted left by
 * 24 or 16), so N, Z, C and V are those of the narrow operation. The host carry after a
 * subtraction is the inverse of x86's CF, so the condition mapping depends on the operation.
 * PF is the parity of the low result byte, as get_PF.
 * Covered: ADD, ADC and SBB (dword), SUB/CMP, AND/OR/XOR/TEST, NEG, INC/DEC (not the CF
 * conditions: CF is the one before), SHL/SHR/SAR (Z, S and P only).
 * Returns the branch over the slow path, or nullptr when there is no inline form.
 * Uses x10-x12, x16, x17. */
#define DRC_INLINE_CONDITIONS

#define CSET(dst, cond) (0x1a9f07e0 + (dst) + (((cond) ^ 1) << 12) )
#define CSINC_ZR(dst, src, cond) (0x1a9f0400 + (dst) + ((src) << 5) + ((cond) << 12) )	// csinc dst, src, wzr, cond
#define CSEL_ZR(dst, src, cond) (0x1a9f0000 + (dst) + ((src) << 5) + ((cond) << 12) )	// csel dst, src, wzr, cond
#define ADDS_REG(dst, src1, src2) (0x2b000000 + (dst) + ((src1) << 5) + ((src2) << 16) )
#define SUBS_REG(dst, src1, src2) (0x6b000000 + (dst) + ((src1) << 5) + ((src2) << 16) )
#define ADCS_REG(dst, src1, src2) (0x3a000000 + (dst) + ((src1) << 5) + ((src2) << 16) )
#define SBCS_REG(dst, src1, src2) (0x7a000000 + (dst) + ((src1) << 5) + ((src2) << 16) )
#define EOR_REG_LSR_IMM(dst, src1, src2, imm) (EOR_REG_LSL_IMM(dst, src1, src2, imm) + 0x00400000 )
#define TST_IMM1(reg) (0x7200001f + ((reg) << 5) )

enum DrcFlagKind { DRC_FK_ADD, DRC_FK_ADC, DRC_FK_SUB, DRC_FK_SBB, DRC_FK_LOGIC, DRC_FK_INC, DRC_FK_DEC, DRC_FK_NEG, DRC_FK_SHIFT };

// the kind and size (0 byte, 1 word, 2 dword) of a lazy flags type; false for others
static bool gen_flag_kind(Bitu ftype,DrcFlagKind& kind,Bitu& size) {
	if (ftype>=t_ADDb && ftype<=t_ADDd) { kind=DRC_FK_ADD; size=ftype-t_ADDb; }
	else if (ftype>=t_ADCb && ftype<=t_ADCd) { kind=DRC_FK_ADC; size=ftype-t_ADCb; }
	else if (ftype>=t_SUBb && ftype<=t_SUBd) { kind=DRC_FK_SUB; size=ftype-t_SUBb; }
	else if (ftype>=t_SBBb && ftype<=t_SBBd) { kind=DRC_FK_SBB; size=ftype-t_SBBb; }
	else if (ftype>=t_CMPb && ftype<=t_CMPd) { kind=DRC_FK_SUB; size=ftype-t_CMPb; }
	else if (ftype>=t_ORb && ftype<=t_ORd) { kind=DRC_FK_LOGIC; size=ftype-t_ORb; }
	else if (ftype>=t_ANDb && ftype<=t_ANDd) { kind=DRC_FK_LOGIC; size=ftype-t_ANDb; }
	else if (ftype>=t_XORb && ftype<=t_XORd) { kind=DRC_FK_LOGIC; size=ftype-t_XORb; }
	else if (ftype>=t_TESTb && ftype<=t_TESTd) { kind=DRC_FK_LOGIC; size=ftype-t_TESTb; }
	else if (ftype>=t_INCb && ftype<=t_INCd) { kind=DRC_FK_INC; size=ftype-t_INCb; }
	else if (ftype>=t_DECb && ftype<=t_DECd) { kind=DRC_FK_DEC; size=ftype-t_DECb; }
	else if (ftype>=t_NEGb && ftype<=t_NEGd) { kind=DRC_FK_NEG; size=ftype-t_NEGb; }
	else if (ftype>=t_SHLb && ftype<=t_SHLd) { kind=DRC_FK_SHIFT; size=ftype-t_SHLb; }
	else if (ftype>=t_SHRb && ftype<=t_SHRd) { kind=DRC_FK_SHIFT; size=ftype-t_SHRb; }
	else if (ftype>=t_SARb && ftype<=t_SARd) { kind=DRC_FK_SHIFT; size=ftype-t_SARb; }
	else return false;
	return size<=2;
}

// whether condition cc can be had inline after an operation of this kind and size
static bool gen_flag_cc_ok(DrcFlagKind kind,Bitu size,unsigned int cc) {
	const bool cf_cond=(cc==2 || cc==3 || cc==6 || cc==7);		// B, NB, BE, NBE
	const bool of_cond=(cc==0 || cc==1 || cc>=12);			// O, NO, L, NL, LE, NLE
	// the carry-in of ADC/SBB at the bit position of a narrow operation: dword only
	if ((kind==DRC_FK_ADC || kind==DRC_FK_SBB) && size!=2) return false;
	// INC/DEC keep CF; shifts: CF and OF only defined for a count of 1
	if ((kind==DRC_FK_INC || kind==DRC_FK_DEC) && cf_cond) return false;
	if (kind==DRC_FK_SHIFT && (cf_cond || of_cond)) return false;
	return true;
}

// host C is x86's CF after these (the inverse after a subtraction)
static bool gen_flag_add_sense(DrcFlagKind kind) {
	return kind==DRC_FK_ADD || kind==DRC_FK_ADC || kind==DRC_FK_INC;
}

/* Redo the operation of the lazy flags (lflags, through x27) on the host: NZCV as x86's flags,
 * the result in w12, both in the top bits for byte and word (shift 24 or 16). Uses x10-x12, x17. */
static void gen_flags_redo(DrcFlagKind kind,unsigned int shift) {
	switch (kind) {
	case DRC_FK_ADD: case DRC_FK_ADC: case DRC_FK_SUB: case DRC_FK_SBB:
		gen_im_ld(temp1, &lflags.var1, 4);
		gen_im_ld(temp2, &lflags.var2, 4);
		if (shift) {
			cache_addd( MOV_REG_LSL_IMM(temp1, temp1, shift) );	// lsl w10, w10, #shift
			cache_addd( MOV_REG_LSL_IMM(temp2, temp2, shift) );	// lsl w11, w11, #shift
		}
		if (kind==DRC_FK_ADC || kind==DRC_FK_SBB) {
			gen_im_ld(HOST_x17, &lflags.oldcf, 1);		// ldrb w17, [oldcf] (0 or 1)
			if (kind==DRC_FK_ADC) cache_addd( SUB_IMM(HOST_wzr, HOST_x17, 1, 0) | 0x20000000 );	// cmp w17, #1: C = oldcf
			else cache_addd( SUBS_REG(HOST_wzr, HOST_wzr, HOST_x17) );	// cmp wzr, w17: C = !oldcf
		}
		if (kind==DRC_FK_ADD) cache_addd( ADDS_REG(temp3, temp1, temp2) );
		else if (kind==DRC_FK_ADC) cache_addd( ADCS_REG(temp3, temp1, temp2) );
		else if (kind==DRC_FK_SUB) cache_addd( SUBS_REG(temp3, temp1, temp2) );
		else cache_addd( SBCS_REG(temp3, temp1, temp2) );
		break;
	case DRC_FK_LOGIC: case DRC_FK_SHIFT:
		gen_im_ld(temp3, &lflags.res, 4);
		if (shift) cache_addd( MOV_REG_LSL_IMM(temp3, temp3, shift) );
		cache_addd( CMP_IMM(temp3, 0, 0) );				// cmp w12, #0: N, Z; C=1 (no borrow), V=0
		break;
	case DRC_FK_NEG:
		gen_im_ld(temp1, &lflags.var1, 4);
		if (shift) cache_addd( MOV_REG_LSL_IMM(temp1, temp1, shift) );
		cache_addd( SUBS_REG(temp3, HOST_wzr, temp1) );		// negs w12, w10
		break;
	case DRC_FK_INC: case DRC_FK_DEC:
		gen_im_ld(temp1, &lflags.var1, 4);
		if (shift) {
			cache_addd( MOV_REG_LSL_IMM(temp1, temp1, shift) );
			gen_mov_dword_to_reg_imm(temp2, 1u << shift);			// 1 at the bit position of the operation
			if (kind==DRC_FK_INC) cache_addd( ADDS_REG(temp3, temp1, temp2) );
			else cache_addd( SUBS_REG(temp3, temp1, temp2) );
		} else {
			if (kind==DRC_FK_INC) cache_addd( ADDS_IMM(temp3, temp1, 1) );
			else cache_addd( SUB_IMM(temp3, temp1, 1, 0) | 0x20000000 );	// subs w12, w10, #1
		}
		break;
	}
}

// the host condition for x86 condition cc, or -1 for the ones that need more (P, NP; BE and NBE
// with the host carry as CF)
static int gen_x86cc_to_host(unsigned int cc,bool add_sense) {
	static const int8_t sub_map[16]={
		DRC_CC_VS, DRC_CC_VC, DRC_CC_CC, DRC_CC_CS, DRC_CC_EQ, DRC_CC_NE, DRC_CC_LS, DRC_CC_HI,
		DRC_CC_MI, DRC_CC_PL, -1, -1, DRC_CC_LT, DRC_CC_GE, DRC_CC_LE, DRC_CC_GT };
	cc&=15;
	if (add_sense) {
		if (cc==2) return DRC_CC_CS;
		if (cc==3) return DRC_CC_CC;
		if (cc==6 || cc==7) return -1;
	}
	return sub_map[cc];
}

// FC_RETOP = x86 condition cc (0/1) from the host flags and result of gen_flags_redo
static void gen_cset_x86cc(unsigned int cc,bool add_sense,unsigned int shift) {
	const int c=gen_x86cc_to_host(cc,add_sense);
	if (c>=0) {
		cache_addd( CSET(FC_RETOP, (unsigned int)c) );
	} else if (cc==10 || cc==11) {					// P, NP: parity of the low result byte
		cache_addd( UBFM(HOST_x17, temp3, shift, shift+7) );		// ubfx w17, w12, #shift, #8
		cache_addd( EOR_REG_LSR_IMM(HOST_x17, HOST_x17, HOST_x17, 4) );	// eor w17, w17, w17, lsr #4
		cache_addd( EOR_REG_LSR_IMM(HOST_x17, HOST_x17, HOST_x17, 2) );	// eor w17, w17, w17, lsr #2
		cache_addd( EOR_REG_LSR_IMM(HOST_x17, HOST_x17, HOST_x17, 1) );	// eor w17, w17, w17, lsr #1
		cache_addd( TST_IMM1(HOST_x17) );				// tst w17, #1: odd number of bits set
		cache_addd( CSET(FC_RETOP, cc==10 ? DRC_CC_EQ : DRC_CC_NE) );	// PF=1 for an even number
	} else if (cc==6) {							// BE, host carry as CF
		cache_addd( CSET(FC_RETOP, DRC_CC_EQ) );			// ZF
		cache_addd( CSINC_ZR(FC_RETOP, FC_RETOP, DRC_CC_CC) );	// or CF
	} else {								// NBE, host carry as CF
		cache_addd( CSET(FC_RETOP, DRC_CC_NE) );			// !ZF
		cache_addd( CSEL_ZR(FC_RETOP, FC_RETOP, DRC_CC_CC) );	// and !CF
	}
}

static uint8_t* gen_branchflag_inline(unsigned int cc,Bitu ftype) {
	DrcFlagKind kind;
	Bitu size;
	if (!gen_flag_kind(ftype,kind,size) || ftype>4095) return nullptr;
	if (!gen_flag_cc_ok(kind,size,cc)) return nullptr;
	const unsigned int shift=(size==0) ? 24 : (size==1 ? 16 : 0);	// the operation in the top bits

	DrcInlineMemFix fix;
	gen_im_ld(temp1, &lflags.type, 4);				// ldr w10, [lflags.type]
	cache_addd( CMP_IMM(temp1, ftype, 0) );				// cmp w10, #ftype
	gen_im_jcc(fix, B_COND(DRC_CC_NE));				// b.ne slow
	gen_flags_redo(kind,shift);
	gen_cset_x86cc(cc,gen_flag_add_sense(kind),shift);

	uint8_t* done = gen_im_b();					// b over the slow path
	gen_im_fill_all(fix);
	return done;
}


/* ADD/SUB/CMP/AND/OR/XOR/TEST on dwords whose flags the next instruction (a Jcc) reads: the
 * lazy flags are set in the generated code instead of the dynrec_*_dword helper call, the same
 * stores (var1, var2, res, type). Operands in FC_OP1/FC_OP2, result in FC_RETOP. The flags
 * optimization never rewrites this code: it is not queued with a position (dyn_queue_ftype). */
#define DRC_INLINE_LAZYFLAGS

static void gen_lazyflags_dword(Bitu ftype) {
	gen_im_st(FC_OP1, &lflags.var1, 4);				// str w0, [var1]
	gen_im_st(FC_OP2, &lflags.var2, 4);				// str w1, [var2]
	switch (ftype) {
		case t_ADDd: cache_addd( ADD_REG_LSL_IMM(FC_RETOP, FC_OP1, FC_OP2, 0) ); break;
		case t_SUBd: case t_CMPd: cache_addd( SUB_REG_LSL_IMM(FC_RETOP, FC_OP1, FC_OP2, 0) ); break;
		case t_ANDd: case t_TESTd: cache_addd( AND_REG_LSL_IMM(FC_RETOP, FC_OP1, FC_OP2, 0) ); break;
		case t_ORd: cache_addd( ORR_REG_LSL_IMM(FC_RETOP, FC_OP1, FC_OP2, 0) ); break;
		case t_XORd: cache_addd( EOR_REG_LSL_IMM(FC_RETOP, FC_OP1, FC_OP2, 0) ); break;
		default: E_Exit("gen_lazyflags_dword: type %d",(int)ftype);
	}
	gen_im_st(FC_RETOP, &lflags.res, 4);				// str w0, [res]
	gen_mov_dword_to_reg_imm(HOST_x17, (uint32_t)ftype);
	gen_im_st(HOST_x17, &lflags.type, 8);				// str x17, [type]
}

/* In place of the call to the full helper of a dword ALU op (dynrec_add_dword and the like), the
 * same work in the call sequence's 5 instructions: stores var1, var2, res and type of the lazy
 * flags (x27), the result in FC_RETOP. gen_fill_function_ptr overwrites the 5 instructions as it
 * does the call when the flags turn out to be unused. Uses w0 (as the call) and x17. */
#define DRC_INLINE_LAZYCALL
#define STP32_IMM(reg1, reg2, addr, imm) (0x29000000 + (reg1) + ((reg2) << 10) + ((addr) << 5) + ((imm) << 13) )
static_assert(offsetof(LazyFlags,var2)==4 && offsetof(LazyFlags,res)==8 && offsetof(LazyFlags,type)==16 && sizeof(lflags.type)==8,
	"gen_lazyflags_call_dword: lflags layout");

static void gen_lazyflags_call_dword(Bitu ftype) {
	uint8_t* const start=cache.pos;
	cache_addd( STP32_IMM(FC_OP1, FC_OP2, DRC_LFLAGS_ADDR, 0) );		// stp w0, w1, [x27]: var1, var2
	switch (ftype) {
		case t_ADDd: cache_addd( ADD_REG_LSL_IMM(FC_RETOP, FC_OP1, FC_OP2, 0) ); break;
		case t_SUBd: case t_CMPd: cache_addd( SUB_REG_LSL_IMM(FC_RETOP, FC_OP1, FC_OP2, 0) ); break;
		case t_ANDd: case t_TESTd: cache_addd( AND_REG_LSL_IMM(FC_RETOP, FC_OP1, FC_OP2, 0) ); break;
		case t_ORd: cache_addd( ORR_REG_LSL_IMM(FC_RETOP, FC_OP1, FC_OP2, 0) ); break;
		case t_XORd: cache_addd( EOR_REG_LSL_IMM(FC_RETOP, FC_OP1, FC_OP2, 0) ); break;
		default: E_Exit("gen_lazyflags_call_dword: type %d",(int)ftype);
	}
	cache_addd( STR_IMM(FC_RETOP, DRC_LFLAGS_ADDR, 8) );			// str w0, [x27, #8]: res
	cache_addd( MOVZ(HOST_w17, (uint32_t)ftype, 0) );			// movz w17, #ftype
	cache_addd( STR64_IMM(HOST_x17, DRC_LFLAGS_ADDR, 16) );			// str x17, [x27, #16]: type
	if (cache.pos!=start+DRC_CALL_SEQUENCE_SIZE) E_Exit("gen_lazyflags_call_dword: size");
}

/* INC (inc) or DEC of the dword in FC_OP1 into FC_RETOP whose flags the next instruction (a Jcc)
 * reads, done in the generated code instead of dynrec_inc_dword/dynrec_dec_dword: those keep CF by
 * LoadCF, get_CF of the lazy flags before. prev is the type of the block's last flag-setting
 * instruction; when lflags.type is that at run time, CF comes from redoing it on the host
 * (gen_flags_redo), or stays in reg_flags (t_UNKNOWN, INC, DEC). Any other type goes to the slow
 * path, the helper call that follows. Returns the branch over it, or nullptr when there is no
 * inline form for prev. Uses x10-x12, x16, x17. */
#define DRC_INLINE_INCDEC

static uint8_t* gen_incdec_dword_inline(bool inc,Bitu prev) {
	DrcFlagKind kind=DRC_FK_ADD;
	Bitu size=2;
	bool need_cf=true;
	if (prev==t_UNKNOWN || (prev>=t_INCb && prev<=t_DECd)) need_cf=false;
	else if (!gen_flag_kind(prev,kind,size) || !gen_flag_cc_ok(kind,size,2)) return nullptr;
	if (prev>=4096) return nullptr;
	DrcInlineMemFix fix;
	gen_im_ld(temp1, &lflags.type, 4);				// ldr w10, [lflags.type]
	cache_addd( CMP_IMM(temp1, prev, 0) );				// cmp w10, #prev
	gen_im_jcc(fix, B_COND(DRC_CC_NE));				// b.ne slow
	if (need_cf) {
		gen_flags_redo(kind,size==0 ? 24u : (size==1 ? 16u : 0u));
		cache_addd( CSET(temp2, gen_flag_add_sense(kind) ? DRC_CC_CS : DRC_CC_CC) );	// cset w11, CF
		gen_im_ld(temp1, &reg_flags, 4);			// ldr w10, [reg_flags]
		cache_addd( 0x33000000 + temp1 + (temp2 << 5) );		// bfi w10, w11, #0, #1
		gen_im_st(temp1, &reg_flags, 4);			// str w10, [reg_flags]
	}
	gen_im_st(FC_OP1, &lflags.var1, 4);				// str w0, [var1]
	if (inc) cache_addd( ADD_IMM(FC_RETOP, FC_OP1, 1, 0) );		// add w0, w0, #1
	else cache_addd( SUB_IMM(FC_RETOP, FC_OP1, 1, 0) );		// sub w0, w0, #1
	gen_im_st(FC_RETOP, &lflags.res, 4);				// str w0, [res]
	gen_mov_dword_to_reg_imm(HOST_x17, (uint32_t)(inc ? t_INCd : t_DECd));
	gen_im_st(HOST_x17, &lflags.type, 8);				// str x17, [type]
	uint8_t* done = gen_im_b();					// b over the slow path
	gen_im_fill_all(fix);
	return done;
}

/* The Jcc (cc in BR_* order, the x86 condition code) right after gen_lazyflags_dword: lflags.type
 * is ftype for sure, so the op is redone on the host from the stored lazy flags and the branch is
 * taken on the host flags (the code in between changed them). Returns the position of the taken
 * branch (b.cond or cbnz), for gen_fill_branch, as gen_create_branch_on_nonzero. */
static DRC_PTR_SIZE_IM gen_lazyflags_jcc(unsigned int cc,Bitu ftype) {
	DrcFlagKind kind;
	Bitu size;
	if (!gen_flag_kind(ftype,kind,size) || size!=2) E_Exit("gen_lazyflags_jcc: type %d",(int)ftype);
	gen_flags_redo(kind,0);
	const int c=gen_x86cc_to_host(cc,gen_flag_add_sense(kind));
	if (c>=0) {
		cache_addd( B_COND((unsigned int)c) );				// b.cond taken
	} else {
		gen_cset_x86cc(cc,gen_flag_add_sense(kind),0);
		cache_addd( CBNZ32(FC_RETOP) );					// cbnz w0, taken
	}
	return (DRC_PTR_SIZE_IM)cache.pos-4;
}


/* The checks around each x87 instruction (dyn_fpu_pre_instruction, dyn_fpu_post_instruction)
 * test the state inline and only call C when it has something to do (decoder.h). */
#define DRC_INLINE_FPU_CHECKS
static_assert(FPUStatusWord::exceptionMask==0x3f,"gen_fpu_no_unmasked_exception: tst #0x3f");
static_assert((CR0_FPUEMULATION|CR0_TASKSWITCH)==0xc,"gen_fpu_no_coprocessor_exception: tst #0xc");

// no unmasked exception pending ((sw & ~cw & 3Fh) == 0): a b.eq to fill with gen_im_fill
static uint8_t* gen_fpu_no_unmasked_exception(void) {
	gen_im_ld(temp1, &fpu.cw.reg, 2);				// ldrh w10, [fpu.cw]
	gen_im_ld(temp2, &fpu.sw.reg, 2);				// ldrh w11, [fpu.sw]
	cache_addd( 0x0a200000 + temp1 + (temp2 << 5) + (temp1 << 16) );	// bic w10, w11, w10
	cache_addd( 0x7200141f + (temp1 << 5) );			// tst w10, #0x3f
	uint8_t* pos=cache.pos;
	cache_addd( B_COND(DRC_CC_EQ) );				// b.eq over the call
	return pos;
}

// CR0.EM and CR0.TS clear: a b.eq to fill with gen_im_fill
static uint8_t* gen_fpu_no_coprocessor_exception(void) {
	gen_im_ld(temp1, &cpu.cr0, 4);				// ldr w10, [cpu.cr0]
	cache_addd( 0x721e041f + (temp1 << 5) );			// tst w10, #0xc
	uint8_t* pos=cache.pos;
	cache_addd( B_COND(DRC_CC_EQ) );				// b.eq over the call
	return pos;
}


/* Block exits whose target is only known at run time (near RET, JMP/CALL Ev, far transfers, INT,
 * mode changes; dyn_return(BR_Normal)) jump to a shared stub instead of returning to the run loop.
 * The stub looks the linear CS:EIP up in drc_dispatch, which the run loop fills, and jumps to the
 * code of the entry when the TLB read handler of its page is still the code page the block was
 * found in. An entry is dropped when its block is cleared (gen_dispatch_forget, from Clear()), so
 * it never names a block that is gone, and the page handler check covers a changed mapping: that
 * is what the run loop's MakeCodePage + FindCacheBlock would find. The entry holds everything the
 * stub needs, so a hit loads nothing from the block. Anything else returns BR_Normal as before. */
#define DRC_DISPATCH
#define DRC_DISPATCH_FORGET
#define DRC_DISPATCH_SIZE 2048u
static struct DrcDispatchEntry {
	uint32_t lin;
	uint32_t unused;
	void * handler;			// the block's code page; never a TLB read handler when free
	uint8_t * xstart;		// the block's code, executable address
	CacheBlockDynRec * block;
} drc_dispatch[DRC_DISPATCH_SIZE];
static_assert(sizeof(DrcDispatchEntry)==32,"the stub indexes drc_dispatch with lsl #5");
static uint8_t * drc_dispatch_stub = nullptr;	/* executable address */
static void * const drc_dispatch_free = (void*)(uintptr_t)1;

static INLINE void gen_dispatch_note(uint32_t lin,CacheBlockDynRec * block) {
	const uint32_t idx = (lin ^ (lin >> 11u)) & (DRC_DISPATCH_SIZE - 1u);
	DrcDispatchEntry &e = drc_dispatch[idx];
	e.lin = lin;
	e.handler = block->page.handler;
	e.xstart = block->cache.xstart;
	e.block = block;
	block->dispatch_slot = idx + 1u;
}

static void gen_dispatch_forget(CacheBlockDynRec * block) {
	if (!block->dispatch_slot) return;
	DrcDispatchEntry &e = drc_dispatch[block->dispatch_slot - 1u];
	if (e.block == block) {
		e.handler = drc_dispatch_free;
		e.block = nullptr;
	}
	block->dispatch_slot = 0;
}

/* the lookup at cache.pos (the link block page): jumps to the block on a hit and falls
 * through on a miss, where the caller emits the BR_Normal return */
static void gen_dispatch_init(void) {
	DrcInlineMemFix fix;
	for (Bitu i=0;i<DRC_DISPATCH_SIZE;i++) {
		drc_dispatch[i].lin = 0;
		drc_dispatch[i].handler = drc_dispatch_free;
		drc_dispatch[i].xstart = nullptr;
		drc_dispatch[i].block = nullptr;
	}
	drc_dispatch_stub=(uint8_t*)cache_rwtox(cache.pos);

	gen_im_ld(temp1, &Segs.phys[cs], 4);					// ldr w10, [cs base]
	gen_im_ld(temp2, &reg_eip, 4);						// ldr w11, [eip]
	cache_addd( ADD_REG_LSL_IMM(temp1, temp1, temp2, 0) );			// add w10, w10, w11: linear CS:EIP
	cache_addd( EOR_REG_LSR_IMM(temp2, temp1, temp1, 11) );		// eor w11, w10, w10, lsr #11
	cache_addd( UBFM(temp2, temp2, 0, 10) );				// and w11, w11, #(DRC_DISPATCH_SIZE-1)
	gen_mov_qword_to_reg_imm(temp3, (uint64_t)&drc_dispatch[0]);		// x12 = drc_dispatch
	cache_addd( 0x8b001400 + temp3 + (temp3 << 5) + (temp2 << 16) );	// add x12, x12, x11, lsl #5: the entry
	cache_addd( UBFM(HOST_x14, temp1, 12, 31) );				// lsr w14, w10, #12
	cache_addd( LDR64_REG_LSL_IMM(HOST_x17, DRC_TLB_READHANDLER, HOST_x14, 1) );	// ldr x17, [x26, x14, lsl #3]
	cache_addd( 0xa9403c00 + HOST_x13 + (temp3 << 5) + (1u << 15) );	// ldp x13, x15, [x12, #8]: handler, xstart
	cache_addd( LDR_IMM(HOST_x14, temp3, 0) );				// ldr w14, [x12]: entry.lin
	cache_addd( CMP_REG(HOST_x14, temp1) );					// cmp w14, w10
	gen_im_jcc(fix, B_COND(DRC_CC_NE));					// b.ne miss
	cache_addd( CMP64_REG(HOST_x17, HOST_x13) );				// cmp x17, x13
	gen_im_jcc(fix, B_COND(DRC_CC_NE));					// b.ne miss
	cache_addd( BR(HOST_x15) );						// br x15
	gen_im_fill_all(fix);
}

/* b to the dispatch stub (between executable addresses of the code cache) */
static void gen_dispatch_jmp(void) {
	const int64_t diff = (int64_t)(drc_dispatch_stub - (uint8_t*)cache_rwtox(cache.pos));
	cache_addd( 0x14000000 + (uint32_t)((diff >> 2) & 0x03ffffff) );	// b drc_dispatch_stub
}


/* Linked block exits branch directly: each exit starts with a slot (dyn_jmp_link) that is a nop
 * while the exit is not linked, so the indirect jump through link[].to that follows runs, and a
 * "b" to the linked block once it is (gen_link_patch, called by LinkTo and when a link is
 * undone). Not done when the code cache is switched with mprotect (no writable alias), where
 * the slot stays a nop. */
#define DRC_LINK_PATCH

static void gen_link_site(void) {
	cache_addd( NOP );
}

static void gen_link_patch(CacheBlockDynRec * from,Bitu index) {
	uint8_t * site=from->link[index].site;
	if (site==nullptr || dyncore_method==DYNCOREM_MPROTECT_RW_RX) return;
	uint32_t ins=NOP;
	const CacheBlockDynRec * to=from->link[index].to;
	if (to!=&link_blocks[index]) {
		const int64_t diff=(int64_t)(to->cache.xstart-(uint8_t*)cache_rwtox(site));
		if ((diff >= -(INT64_C(1) << 27)) && (diff < (INT64_C(1) << 27))) ins=0x14000000+(uint32_t)((diff >> 2) & 0x03ffffff);
	}
	if (*(uint32_t*)site==ins) return;
	*(uint32_t*)site=ins;
	uint8_t * xsite=(uint8_t*)cache_rwtox(site);
#ifdef _MSC_VER
	FlushInstructionCache(GetCurrentProcess(), xsite, 4);
#else
	__builtin___clear_cache((char*)xsite,(char*)(xsite+4));
#endif
}
