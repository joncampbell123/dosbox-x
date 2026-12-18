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

/* Idle loops for the dynamic cores (dynamic_x86, dynamic_rec), included by each core's decoder
 * when it defines DYN_IDLE_SKIP (it needs an inline RAM read path).
 *
 * A block that only reads memory into registers, compares and jumps back to its own start (a
 * program waiting for a timer tick counter: "l: cmp eax,[tick]; jne l") cannot leave the loop
 * until an interrupt or a device event changes that memory, and those only happen when the
 * slice ends: the PIC ends each slice at the next scheduled event. Such a loop ends the slice
 * at its back edge, as HLT does (dyn_idle_skip), instead of spinning until the cycles are used
 * up. Emulated time and the scheduled events stay as they were, and an interrupt is taken at
 * its scheduled time (before, the last block could overrun the slice end by a few cycles and
 * delay it by that much). Otherwise only the number of iterations changes, which the guest
 * cannot see.
 *
 * The block is recognized from its guest code before it is translated (dyn_idle_scan): up to
 * DYN_IDLE_MAX instructions in one page, MOV to a register (8/16/32 bits, not from or to a
 * segment register, no memory writes), LEA, MOV reg,imm, CMP, TEST, and ADD/SUB/AND/OR/XOR
 * into a register, then a Jcc to the block start. A pass must leave the state as it found it:
 * every register bit that the loop writes and that is read (also as an address or an ALU
 * destination) must be written earlier in the same pass, so counters and other loop-carried
 * values ("inc ecx", "add eax,1") do not qualify. The decoder must then decode exactly the
 * instructions found (dyn_idle.next), else the block is a normal one.
 * At run time a memory read that leaves the inline RAM path (a device handler, a page
 * crossing, a call for the segment check) sets dyn_idle_slowread: that pass does not skip,
 * since a device's memory may change with time. The block clears it at its start.
 *
 * With allow_call, the loop may also go through a function: the Jcc goes back to a CALL rel32
 * right before the block (whose return address is the block start), and the function called
 * only loads 32-bit registers from fixed addresses (MOV eAX,[moffs32] or MOV r32,[disp32])
 * before its RET ("l: call I_GetTime; mov ecx,eax; sub ecx,ebx; jz l"). Its registers count as
 * written before the block's instructions; the CALL and RET leave ESP as it was, and the return
 * address the CALL stores is the same every pass. That code is outside the block, so a write to
 * it does not invalidate the block: at the back edge the skip checks that the CALL and the
 * function are still the bytes scanned and that the function's reads go to RAM
 * (dyn_idle_skip_call), else that pass does not skip. */

#ifndef DOSBOX_DYN_IDLE_H
#define DOSBOX_DYN_IDLE_H

#include "pic.h"

#define DYN_IDLE_MAX 8
static struct {
	bool active;			// the block being made is an idle loop so far
	unsigned int count;		// its instructions, the last one is the Jcc
	unsigned int next;		// the next one the decoder is to decode
	uint16_t start[DYN_IDLE_MAX];	// their offsets from the block start
	bool call;			// the loop goes through the function call before the block
	unsigned int call_idx;		// its dyn_idle_calls entry
} dyn_idle;

/* the CALL and function of a call loop (see above), checked again at its back edge */
#define DYN_IDLE_CALLS 64
#define DYN_IDLE_FMAX 16
#define DYN_IDLE_CALL_LEN 5
static struct DynIdleCall {
	uint32_t block_lin;		// the loop block's linear address; 0 for a free entry
	uint32_t call_lin;		// the CALL (block_lin-5)
	uint32_t func_lin;		// the function
	uint8_t call_bytes[DYN_IDLE_CALL_LEN];
	uint8_t func_len;
	uint8_t func_bytes[DYN_IDLE_FMAX];	// up to and with its RET
	uint8_t nread;
	uint8_t read_seg[2];
	uint32_t read_disp[2];
} dyn_idle_calls[DYN_IDLE_CALLS];
static unsigned int dyn_idle_calls_next;
static Bitu dyn_idle_slowread;		// a memory read of this pass took the slow path

/* at the back edge of an idle loop block: end the slice as HLT does, unless a read of this
 * pass went to a device, single stepping, or an interrupt may be due now */
static void dyn_idle_skip(void) {
	if (dyn_idle_slowread) return;
	if (CPU_Cycles<=0) return;
	if (GETFLAG(TF)) return;
	if (PIC_IRQCheck && GETFLAG(IF)) return;
	CPU_IODelayRemoved+=CPU_Cycles;				// as HLT: not CPU time for cycles=max
	CPU_Cycles=0;
}

/* the bytes at a linear address, when the page is RAM with a direct read pointer (no device
 * handler, nothing that can fault) and they are within it; nullptr otherwise */
static inline const uint8_t * dyn_idle_ram(const uint32_t lin,const Bitu len) {
	if ((lin & 4095u) + len > 4096u) return nullptr;
	const HostPt base=get_tlb_read(lin);
	if (!base) return nullptr;
	return (const uint8_t *)(base+lin);
}

/* the function called by the CALL before the block at start, for a call loop: fills e (but for
 * block_lin) and marks the registers it writes in written; false if it does not qualify */
static bool dyn_idle_scan_call(const PhysPt start,DynIdleCall &e,unsigned int written[8]) {
	if (!cpu.code.big || (start & 4095u) < DYN_IDLE_CALL_LEN) return false;
	const uint32_t call_lin=(uint32_t)start-DYN_IDLE_CALL_LEN;
	const uint8_t * c=dyn_idle_ram(call_lin,DYN_IDLE_CALL_LEN);
	if (!c || c[0]!=0xe8) return false;
	const int32_t rel=(int32_t)((uint32_t)c[1] | ((uint32_t)c[2]<<8) | ((uint32_t)c[3]<<16) | ((uint32_t)c[4]<<24));
	const uint32_t func_lin=(uint32_t)start+(uint32_t)rel;
	const Bitu flen=(Bitu)(4096u-(func_lin & 4095u)) < DYN_IDLE_FMAX ? (Bitu)(4096u-(func_lin & 4095u)) : DYN_IDLE_FMAX;
	const uint8_t * f=dyn_idle_ram(func_lin,flen);
	if (!f) return false;
	Bitu n=0;
	e.nread=0;
	for (;;) {
		unsigned int seg=ds;
		bool prefixed=true;
		switch (f[n]) {
			case 0x26: seg=es; break;
			case 0x2e: seg=cs; break;
			case 0x36: seg=ss; break;
			case 0x3e: seg=ds; break;
			case 0x64: seg=fs; break;
			case 0x65: seg=gs; break;
			default: prefixed=false; break;
		}
		if (prefixed) n++;
		if (n>=flen) return false;
		unsigned int reg;
		if (f[n]==0xc3) {
			if (prefixed) return false;
			n++;
			break;
		} else if (f[n]==0xa1) {				// MOV EAX,[moffs32]
			reg=0;
			n++;
		} else if (f[n]==0x8b && n+1<flen && (f[n+1] & 0xc7u)==0x05u) {	// MOV r32,[disp32]
			reg=(f[n+1]>>3) & 7u;
			if (reg==4) return false;		// ESP
			n+=2;
		} else return false;
		if (n+4>flen || e.nread>=2) return false;
		e.read_seg[e.nread]=(uint8_t)seg;
		e.read_disp[e.nread]=(uint32_t)f[n] | ((uint32_t)f[n+1]<<8) | ((uint32_t)f[n+2]<<16) | ((uint32_t)f[n+3]<<24);
		e.nread++;
		written[reg]=32;
		n+=4;
	}
	if (!e.nread) return false;
	e.call_lin=call_lin;
	e.func_lin=func_lin;
	memcpy(e.call_bytes,c,DYN_IDLE_CALL_LEN);
	e.func_len=(uint8_t)n;
	memcpy(e.func_bytes,f,n);
	return true;
}

/* at the back edge of a call loop block: the CALL and the function are still the ones scanned
 * and the function reads RAM, then as dyn_idle_skip */
static void dyn_idle_skip_call(const unsigned int idx,const uint32_t block_lin) {
	const DynIdleCall &e=dyn_idle_calls[idx];
	if (e.block_lin!=block_lin) return;		// the entry was reused for another loop
	const uint8_t * c=dyn_idle_ram(e.call_lin,DYN_IDLE_CALL_LEN);
	if (!c || memcmp(c,e.call_bytes,DYN_IDLE_CALL_LEN)) return;
	const uint8_t * f=dyn_idle_ram(e.func_lin,e.func_len);
	if (!f || memcmp(f,e.func_bytes,e.func_len)) return;
	for (unsigned int i=0;i<e.nread;i++) {
		const uint32_t lin=(uint32_t)Segs.phys[e.read_seg[i]]+e.read_disp[i];
		if (!dyn_idle_ram(lin,4)) return;
	}
	dyn_idle_skip();
}

/* at the start of a block (start: its linear address): whether it is an idle loop; fills
 * dyn_idle.count and dyn_idle.start, and with allow_call dyn_idle.call */
static bool dyn_idle_scan(PhysPt start,bool allow_call=false) {
	dyn_idle.call=false;
	DynIdleCall call_entry;
	unsigned int call_written[8]={0};
	const Bitu avail=4096u-(start&4095u);
	struct IdleOp {
		uint8_t nread;
		uint8_t rreg[6],rwid[6];
		int8_t wreg;			// -1: none
		uint8_t wwid;
	} ops[DYN_IDLE_MAX];
	Bitu n=0;
	unsigned int cnt=0;
	bool flags=false;
	bool ok=true;
	auto byte=[&](Bitu off) -> unsigned int {
		if (off>=avail) { ok=false; return 0; }
		return mem_readb(start+off);
	};
	for (;;) {
		if (cnt>=DYN_IDLE_MAX) return false;
		dyn_idle.start[cnt]=(uint16_t)n;
		IdleOp &o=ops[cnt];
		o.nread=0;o.wreg=-1;o.wwid=0;
		auto rd=[&](unsigned int r,unsigned int w) {
			if (o.nread<6) { o.rreg[o.nread]=(uint8_t)r;o.rwid[o.nread]=(uint8_t)w;o.nread++; }
			else ok=false;
		};
		auto rd8=[&](unsigned int r) { if (r<4) rd(r,8); else rd(r-4u,16); };
		auto wr=[&](unsigned int r,unsigned int w) {
			if (w==8 && r>=4) ok=false;		// AH/CH/DH/BH
			if (r==4) ok=false;			// (E)SP
			o.wreg=(int8_t)r;o.wwid=(uint8_t)w;
		};
		bool opsize=cpu.code.big,addrsize=cpu.code.big,prefixed=false;
		unsigned int b;
		for (;;) {
			b=byte(n);
			if (!ok) return false;
			if (b==0x66) opsize=!opsize;
			else if (b==0x67) addrsize=!addrsize;
			else if (b==0x26 || b==0x2e || b==0x36 || b==0x3e || b==0x64 || b==0x65) {}
			else break;
			prefixed=true;
			n++;
		}
		const unsigned int vw=opsize ? 32u : 16u;
		// the ModR/M operand at n+1: its length from n+1, the address registers read;
		// mod 3 gives the register in rmreg
		unsigned int rmreg=0,modrm=0;
		auto ea=[&]() -> Bitu {
			modrm=byte(n+1);
			const unsigned int mod=modrm>>6,rm=modrm&7u;
			Bitu len=1;
			if (mod==3) { rmreg=rm; return len; }
			if (addrsize) {
				if (rm==4) {
					const unsigned int sib=byte(n+2);
					len++;
					if (((sib>>3)&7u)!=4) rd((sib>>3)&7u,32);
					if ((sib&7u)==5 && mod==0) len+=4;
					else rd(sib&7u,32);
				} else if (rm==5 && mod==0) len+=4;
				else rd(rm,32);
				if (mod==1) len+=1;
				else if (mod==2) len+=4;
			} else {
				static const int8_t r1[8]={3,3,5,5,6,7,5,3},r2[8]={6,7,6,7,-1,-1,-1,-1};
				if (mod==0 && rm==6) len+=2;
				else {
					rd((unsigned int)r1[rm],16);
					if (r2[rm]>=0) rd((unsigned int)r2[rm],16);
				}
				if (mod==1) len+=1;
				else if (mod==2) len+=2;
			}
			return len;
		};
		const unsigned int reg=(byte(n+1)>>3)&7u;
		if (!ok) return false;
		Bitu len;
		if (b>=0x70 && b<=0x7f) {
			if (prefixed || !flags) return false;
			const int8_t d=(int8_t)byte(n+1);
			n+=2;
			if (!ok) return false;
			if ((int64_t)n+d==-(int64_t)DYN_IDLE_CALL_LEN && allow_call) {
				if (!dyn_idle_scan_call(start,call_entry,call_written)) return false;
				dyn_idle.call=true;
			} else if ((int64_t)n+d!=0) return false;
			cnt++;
			break;
		} else if (b==0x0f) {
			if (prefixed || !flags || (byte(n+1)&0xf0u)!=0x80) return false;
			int32_t d;
			if (opsize) { d=(int32_t)(byte(n+2)|(byte(n+3)<<8)|(byte(n+4)<<16)|((uint32_t)byte(n+5)<<24)); n+=6; }
			else { d=(int16_t)(byte(n+2)|(byte(n+3)<<8)); n+=4; }
			if (!ok) return false;
			if ((int64_t)n+d==-(int64_t)DYN_IDLE_CALL_LEN && allow_call) {
				if (!dyn_idle_scan_call(start,call_entry,call_written)) return false;
				dyn_idle.call=true;
			} else if ((int64_t)n+d!=0) return false;
			cnt++;
			break;
		}
		switch (b) {
		case 0x8a: case 0x8b:					// MOV reg,r/m
			len=1+ea();
			if ((modrm>>6)==3) { if (b==0x8a) rd8(rmreg); else rd(rmreg,vw); }
			wr(reg,b==0x8a ? 8 : vw);
			break;
		case 0x88: case 0x89:					// MOV reg,reg (r/m form)
			len=1+ea();
			if ((modrm>>6)!=3) return false;
			if (b==0x88) rd8(reg); else rd(reg,vw);
			wr(rmreg,b==0x88 ? 8 : vw);
			break;
		case 0x8d:						// LEA
			len=1+ea();
			if ((modrm>>6)==3) return false;
			wr(reg,vw);
			break;
		case 0x38: case 0x39: case 0x3a: case 0x3b: case 0x84: case 0x85:	// CMP, TEST
			len=1+ea();
			if ((b&1u)==0) { rd8(reg); if ((modrm>>6)==3) rd8(rmreg); }
			else { rd(reg,vw); if ((modrm>>6)==3) rd(rmreg,vw); }
			flags=true;
			break;
		case 0x02: case 0x03: case 0x0a: case 0x0b: case 0x22: case 0x23:	// ADD/OR/AND/SUB/XOR reg,r/m
		case 0x2a: case 0x2b: case 0x32: case 0x33:
			len=1+ea();
			if ((b&1u)==0) { if ((modrm>>6)==3) rd8(rmreg); rd8(reg); wr(reg,8); }
			else { if ((modrm>>6)==3) rd(rmreg,vw); rd(reg,vw); wr(reg,vw); }
			flags=true;
			break;
		case 0x00: case 0x01: case 0x08: case 0x09: case 0x20: case 0x21:	// the same, r/m,reg: registers only
		case 0x28: case 0x29: case 0x30: case 0x31:
			len=1+ea();
			if ((modrm>>6)!=3) return false;
			if ((b&1u)==0) { rd8(reg); rd8(rmreg); wr(rmreg,8); }
			else { rd(reg,vw); rd(rmreg,vw); wr(rmreg,vw); }
			flags=true;
			break;
		case 0x3c: case 0xa8: rd(0,8); len=2; flags=true; break;		// CMP/TEST AL,imm8
		case 0x3d: case 0xa9: rd(0,vw); len=1+vw/8; flags=true; break;	// CMP/TEST eAX,imm
		case 0x80: case 0x81: case 0x83: case 0xf6: case 0xf7:		// CMP r/m,imm; TEST r/m,imm
			len=1+ea();
			if ((b<0xf6 && reg!=7) || (b>=0xf6 && reg!=0)) return false;
			if ((modrm>>6)==3) { if (b==0x80 || b==0xf6) rd8(rmreg); else rd(rmreg,vw); }
			len+=(b==0x80 || b==0x83 || b==0xf6) ? 1 : vw/8;
			flags=true;
			break;
		case 0xa0: case 0xa1:					// MOV AL/eAX,[moffs]
			len=1+(addrsize ? 4 : 2);
			wr(0,b==0xa0 ? 8 : vw);
			break;
		default:
			if (b>=0xb0 && b<=0xb7) { len=2; wr(b-0xb0u,8); }	// MOV reg8,imm8
			else if (b>=0xb8 && b<=0xbf) { len=1+vw/8; wr(b-0xb8u,vw); }
			else return false;
			break;
		}
		if (!ok) return false;
		n+=len;
		cnt++;
	}
	// every written register bit that is read must be written before, in the same pass
	// (a call loop's function runs first and writes whole registers)
	unsigned int wmax[8]={0},wcur[8]={0};
	for (unsigned int r=0; r<8; r++) wmax[r]=wcur[r]=call_written[r];
	for (unsigned int i=0; i<cnt; i++) if (ops[i].wreg>=0 && ops[i].wwid>wmax[ops[i].wreg]) wmax[ops[i].wreg]=ops[i].wwid;
	for (unsigned int i=0; i<cnt; i++) {
		for (unsigned int k=0; k<ops[i].nread; k++) {
			const unsigned int r=ops[i].rreg[k];
			const unsigned int w=(ops[i].rwid[k]<wmax[r]) ? ops[i].rwid[k] : wmax[r];
			if (w>wcur[r]) return false;
		}
		if (ops[i].wreg>=0 && ops[i].wwid>wcur[ops[i].wreg]) wcur[ops[i].wreg]=ops[i].wwid;
	}
	dyn_idle.count=cnt;
	if (dyn_idle.call) {
		call_entry.block_lin=(uint32_t)start;
		dyn_idle.call_idx=dyn_idle_calls_next;
		dyn_idle_calls[dyn_idle_calls_next]=call_entry;
		dyn_idle_calls_next=(dyn_idle_calls_next+1u) % DYN_IDLE_CALLS;
	}
	return true;
}

/* the decoder at the start of each instruction: still the one found */
static inline void dyn_idle_next(PhysPt op_start,PhysPt code_start) {
	if (dyn_idle.active) {
		if (dyn_idle.next<dyn_idle.count && op_start==code_start+dyn_idle.start[dyn_idle.next]) dyn_idle.next++;
		else dyn_idle.active=false;
	}
}

/* the Jcc at the end of the block jumps to taken_off (from the block start): the back edge */
static inline bool dyn_idle_backedge(uint32_t taken_off) {
	return dyn_idle.active && dyn_idle.next==dyn_idle.count && !dyn_idle.call && taken_off==0;
}

/* the same for a call loop: the Jcc jumps to the CALL before the block */
static inline bool dyn_idle_backedge_call(uint32_t taken_off) {
	return dyn_idle.active && dyn_idle.next==dyn_idle.count && dyn_idle.call &&
		taken_off==(uint32_t)-(int32_t)DYN_IDLE_CALL_LEN;
}

#endif
