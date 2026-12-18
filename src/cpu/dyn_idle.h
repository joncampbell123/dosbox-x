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
 * since a device's memory may change with time. The block clears it at its start. */

#ifndef DOSBOX_DYN_IDLE_H
#define DOSBOX_DYN_IDLE_H

#include "pic.h"

#define DYN_IDLE_MAX 8
static struct {
	bool active;			// the block being made is an idle loop so far
	unsigned int count;		// its instructions, the last one is the Jcc
	unsigned int next;		// the next one the decoder is to decode
	uint16_t start[DYN_IDLE_MAX];	// their offsets from the block start
} dyn_idle;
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

/* at the start of a block (start: its linear address): whether it is an idle loop; fills
 * dyn_idle.count and dyn_idle.start */
static bool dyn_idle_scan(PhysPt start) {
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
			if (!ok || (int64_t)n+d!=0) return false;
			cnt++;
			break;
		} else if (b==0x0f) {
			if (prefixed || !flags || (byte(n+1)&0xf0u)!=0x80) return false;
			int32_t d;
			if (opsize) { d=(int32_t)(byte(n+2)|(byte(n+3)<<8)|(byte(n+4)<<16)|((uint32_t)byte(n+5)<<24)); n+=6; }
			else { d=(int16_t)(byte(n+2)|(byte(n+3)<<8)); n+=4; }
			if (!ok || (int64_t)n+d!=0) return false;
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
	unsigned int wmax[8]={0},wcur[8]={0};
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
	return dyn_idle.active && dyn_idle.next==dyn_idle.count && taken_off==0;
}

#endif
