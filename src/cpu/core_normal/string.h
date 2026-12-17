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

#include "inout.h"
#include "logging.h"

enum STRING_OP_NORMAL {
	// simple string ops
	R_OUTSB,R_OUTSW,R_OUTSD,
	R_INSB, R_INSW, R_INSD,
	R_MOVSB,R_MOVSW,R_MOVSD,
	R_LODSB,R_LODSW,R_LODSD,
	R_STOSB,R_STOSW,R_STOSD,
	// string ops that will stop if a comparison fails
	R_SCASB,R_SCASW,R_SCASD,
	R_CMPSB,R_CMPSW,R_CMPSD
};

#define LoadD(_BLAH) _BLAH

extern int cpu_rep_max;

/* Segment limit checks of the string operands, in the cores that check ModR/M operands (seglimit.h).
 * The source is DS:(E)SI or its segment override, the destination always ES:(E)DI. A violation
 * throws CoreSegLimitFault (#GP, #SS for an SS override); DoString then stores the progress made in
 * (E)SI, (E)DI and (E)CX so that the instruction restarts where it stopped.
 * Windows 98 needs these: the flat data selector of Win32 programs is expand-down with a limit of
 * 95C0h, so a NULL pointer access raises #GP. lstrlenA(NULL) relies on REPNE SCASB faulting on
 * ES:0 and returns 0; without the check it returned the length of the "string" in the real mode
 * interrupt table, and the InstallShield 5 engine of the Sound Blaster Live! CD crashed copying it. */
#if defined(CORE_EA_NONE)
#define STRING_LIMIT_SRC(sz)	Core_SegLimitCheck((uint8_t)core.base_val_ds,si_base+si_index,(sz))
#define STRING_LIMIT_DST(sz)	Core_SegLimitCheck((uint8_t)es,di_base+di_index,(sz))
#else
#define STRING_LIMIT_SRC(sz)
#define STRING_LIMIT_DST(sz)
#endif

/* word accesses of the string instructions: the 8086 wraps a word at offset FFFFh to offset 0 of the
 * segment, as it does for ModR/M operands (core_normal_8086.cpp, last_ea86_offset) */
#if CPU_CORE == CPU_ARCHTYPE_8086
static INLINE uint16_t StrLoadMw(const PhysPt base,const uint32_t idx) {
	const uint16_t o = last_ea86_offset;
	last_ea86_offset = (uint16_t)idx;
	const uint16_t v = LoadMw(base+idx);
	last_ea86_offset = o;
	return v;
}
static INLINE void StrSaveMw(const PhysPt base,const uint32_t idx,const uint16_t val) {
	const uint16_t o = last_ea86_offset;
	last_ea86_offset = (uint16_t)idx;
	SaveMw(base+idx,val);
	last_ea86_offset = o;
}
#else
#define StrLoadMw(base,idx) LoadMw((base)+(idx))
#define StrSaveMw(base,idx,val) SaveMw((base)+(idx),val)
#endif

/* Host runs for REP MOVS/STOS: elements that stay in one page with a direct TLB pointer (read for
 * the source, write for the destination; the dynamic cores' code pages, ROM and I/O handlers have
 * none), do not wrap the index and pass the segment limit checks of the element loops below for the
 * whole run (the first and the last element, the index moves one way) are done on host pointers,
 * element by element in the same order (an overlapping MOVSB still repeats its pattern). Returns the
 * number of elements done, at most max; 0 leaves the next element to the element loop, which raises
 * any fault. String instructions have no ModR/M operand (core.ea_seg is none), so LoadM and SaveM
 * check nothing else. */
static INLINE uint32_t StrRunLen(const PhysPt base,const uint32_t idx,const bool up,const uint32_t mask,const uint32_t size) {
	const uint32_t off=(uint32_t)(base+idx) & 0xfffu;
	if (off+size>0x1000u || idx>mask-(size-1u)) return 0;
	const uint32_t in_page=up ? (0x1000u-off-size)/size+1u : off/size+1u;
	const uint32_t in_index=up ? (mask-(size-1u)-idx)/size+1u : idx/size+1u;
	return in_page<in_index ? in_page : in_index;
}
/* the run's lowest index lo and its last byte hi pass the checks of the element loops */
static INLINE bool StrRunLimitOk(const SegNames seg,const uint32_t lo,const uint64_t hi) {
	if (!do_seg_limits) return true;
	if (Segs.expanddown[seg]) return lo > (uint32_t)SegLimit(seg);
	return hi <= (uint64_t)SegLimit(seg) || (SegLimit(seg) == EANoSegmentLimitMagic && !CPU_SegLimitWrapFaults());
}
template <typename T> static INLINE T StrHostRead(const HostPt p) {
	if (sizeof(T)==1) return (T)host_readb(p);
	if (sizeof(T)==2) return (T)host_readw(p);
	return (T)host_readd(p);
}
template <typename T> static INLINE void StrHostWrite(const HostPt p,const T v) {
	if (sizeof(T)==1) host_writeb(p,(uint8_t)v);
	else if (sizeof(T)==2) host_writew(p,(uint16_t)v);
	else host_writed(p,(uint32_t)v);
}
/* the run of n elements from index idx: lowest index and last byte */
static INLINE void StrRunBounds(const uint32_t idx,const uint32_t n,const bool up,const uint32_t size,uint32_t &lo,uint64_t &hi) {
	if (up) { lo=idx; hi=(uint64_t)idx+(uint64_t)(n-1u)*size+size-1u; }
	else { lo=idx-(n-1u)*size; hi=(uint64_t)idx+size-1u; }
}
/* MOVS (src) or STOS (src == NULL, value v); step is the signed byte step */
template <typename T> static Bitu StrHostRun(const bool movs,const PhysPt si_base,uint32_t &si_index,const PhysPt di_base,uint32_t &di_index,
	const uint32_t add_mask,const Bits step,const Bitu max,const T v) {
	const bool up=step>0;
	uint32_t n=StrRunLen(di_base,di_index,up,add_mask,sizeof(T));
	if (movs && n) { const uint32_t ns=StrRunLen(si_base,si_index,up,add_mask,sizeof(T)); if (ns<n) n=ns; }
	if (n>max) n=(uint32_t)max;
	if (!n) return 0;
	const HostPt wp=get_tlb_write(di_base+di_index);
	if (!wp) return 0;
	const HostPt rp=movs ? get_tlb_read(si_base+si_index) : nullptr;
	if (movs && !rp) return 0;
	uint32_t lo; uint64_t hi;
	StrRunBounds(di_index,n,up,sizeof(T),lo,hi);
	if (!StrRunLimitOk(es,lo,hi)) return 0;
	if (movs) {
		StrRunBounds(si_index,n,up,sizeof(T),lo,hi);
		if (!StrRunLimitOk((SegNames)core.base_val_ds,lo,hi)) return 0;
	}
	HostPt d=wp+(PhysPt)(di_base+di_index);
	if (movs) {
		HostPt s=rp+(PhysPt)(si_base+si_index);
		for (uint32_t i=0;i<n;i++) { StrHostWrite<T>(d,StrHostRead<T>(s)); s+=(intptr_t)step; d+=(intptr_t)step; }
		si_index=(si_index+(uint32_t)(n*(uint32_t)step)) & add_mask;
	} else {
		for (uint32_t i=0;i<n;i++) { StrHostWrite<T>(d,v); d+=(intptr_t)step; }
	}
	di_index=(di_index+(uint32_t)(n*(uint32_t)step)) & add_mask;
	return n;
}
/* at the top of a REP MOVS/STOS element loop: a host run, then the loop condition */
#define STRING_HOST_RUN(movs,T,v,cyc_cap)										\
	if (count > 1) {														\
		const Bitu run_max=(cyc_cap) ? (CPU_Cycles > 0 ? (Bitu)CPU_Cycles : 1u) : count;	\
		const Bitu run_n=StrHostRun<T>(movs,si_base,si_index,di_base,di_index,add_mask,add_index,	\
			run_max < count ? run_max : count,(T)(v));						\
		if (run_n) {														\
			count-=run_n;													\
			CPU_Cycles-=(Bits)run_n;										\
			if (CPU_Cycles <= 0 && (cyc_cap)) break;						\
			continue;														\
		}																	\
	}

void DoString(STRING_OP_NORMAL type) {
	static PhysPt  si_base,di_base;
	static uint32_t	si_index,di_index;
	static uint32_t	add_mask;
	static Bitu	count,count_left;
	static Bits	add_index;

	count_left=0;
	si_base=BaseDS;
	di_base=SegBase(es);
	add_mask=AddrMaskTable[core.prefixes & PREFIX_ADDR];
	si_index=reg_esi & add_mask;
	di_index=reg_edi & add_mask;
	count=reg_ecx & add_mask;
	add_index=cpu.direction;

	if (!TEST_PREFIX_REP) {
		count=1;
	}
	else {
		/* we allow the user to cap our count as a way of making REP string operations interruptible (and at what granularity) */
		/* NTS: This condition is less important now that the loops themselves break when CPU_Cycles <= 0. when this code was
		 *      initially implemented the string ops stubbornly counted through the bytes regardless of pending interrupts and
		 *      it caused problems with code that needed fine timing i.e. demos that played music through the LPT DAC while
		 *      using REP OUTSB to the VGA palette suffered from audio quality problems. at this phase of implementation the
		 *      "interruptible string ops" parameter is now merely a testing parameter that can be used to verify this code
		 *      breaks and restarts string ops correctly. */
		if (cpu_rep_max > 0 && count > (unsigned int)cpu_rep_max) {
			count_left+=count-(unsigned int)cpu_rep_max;
			count=(unsigned int)cpu_rep_max;
		}
	}

#if defined(PREFETCH_CORE)
    if (pq_valid && pq_limit >= (2 * prefetch_unit)) {
        // a REP MOVSB might be a good time for the prefetch queue to empty out old code.
        // Hack for self-erasing exit code in demoscene program [mirrors/hornet/demos/1993/s/stereo.zip]
        // which erases itself with:
        //
        //      REP STOSW       ; blows away own code segment, CX = 0xE000+ or some large value, AL = 0x00
        //      MOV AH,4C       ; remains in prefetch queue
        //      INT 21h         ; remains in prefetch queue
        //                      ; anything past this point doesn't matter
        //
        // While the REP STOSW + MOV AH,4C + INT 21h is small enough to easily fit into the prefetch queue,
        // this fix ensures that it will be in the prefetch queue so the demo part can blow itself away and
        // terminate from prefetch properly without crashing.
        //
        // Another possible fix of course is to NOP out the REP STOSW in the executable.
        Bitu stopat = /*LOADIP without setting core.cseip*/(SegBase(cs)+reg_eip) & (~(prefetch_unit-1ul))/*round down*/;
        for (unsigned int i=0;pq_start < stopat/* do NOT flush out the REP in REP STOSW*/ && i < ((count/4u)+4u);i++) {
            prefetch_lazyflush(core.cseip+pq_limit);
            if ((pq_fill - pq_start) < pq_limit)
                prefetch_filldword();
            else
                break;
        }
    }
#endif

	if (count != 0) {
		try {
#if defined(CORE_EA_NONE)
			/* protected mode type checks (CPU_SegTypeFaults), the same for every element: a write
			 * through a code or read-only ES, a read through an execute-only code segment */
			if (do_seg_limits && cpu.pmode && !(reg_flags & FLAG_VM)) {
				bool src = false, dstw = false, dstr = false;
				switch (type) {
					case R_OUTSB: case R_OUTSW: case R_OUTSD: case R_LODSB: case R_LODSW: case R_LODSD:
						src = true; break;
					case R_INSB: case R_INSW: case R_INSD: case R_STOSB: case R_STOSW: case R_STOSD:
						dstw = true; break;
					case R_MOVSB: case R_MOVSW: case R_MOVSD:
						src = dstw = true; break;
					case R_SCASB: case R_SCASW: case R_SCASD:
						dstr = true; break;
					case R_CMPSB: case R_CMPSW: case R_CMPSD:
						src = dstr = true; break;
					default:
						break;
				}
				if ((src && CPU_SegTypeFaults((unsigned int)core.base_val_ds,false)) ||
					(dstw && CPU_SegTypeFaults(es,true)) || (dstr && CPU_SegTypeFaults(es,false))) {
					CoreSegLimitFault f;
					f.vector = EXCEPTION_GP;
					throw f;
				}
			}
#endif
			switch (type) {
				case R_OUTSB:
					do {
						STRING_LIMIT_SRC(1);
						IO_WriteB(reg_dx,LoadMb(si_base+si_index));
						si_index=(si_index+(Bitu)add_index) & add_mask;
						count--;

						if ((--CPU_Cycles) <= 0) break;
					} while (count != 0); break;
				case R_OUTSW:
					add_index<<=1;
					do {
						STRING_LIMIT_SRC(2);
						IO_WriteW(reg_dx,StrLoadMw(si_base,si_index));
						si_index=(si_index+(Bitu)add_index) & add_mask;
						count--;

						if ((--CPU_Cycles) <= 0) break;
					} while (count != 0); break;
				case R_OUTSD:
					add_index<<=2;
					do {
						STRING_LIMIT_SRC(4);
						IO_WriteD(reg_dx,LoadMd(si_base+si_index));
						si_index=(si_index+(Bitu)add_index) & add_mask;
						count--;

						if ((--CPU_Cycles) <= 0) break;
					} while (count != 0); break;

				case R_INSB:
					do {
						STRING_LIMIT_DST(1);
						PAGING_PrepareWrite(di_base+di_index,1);
						SaveMb(di_base+di_index,IO_ReadB(reg_dx));
						di_index=(di_index+(Bitu)add_index) & add_mask;
						count--;

						if ((--CPU_Cycles) <= 0) break;
					} while (count != 0); break;
				case R_INSW:
					add_index<<=1;
					do {
						STRING_LIMIT_DST(2);
						PAGING_PrepareWrite(di_base+di_index,2);
						StrSaveMw(di_base,di_index,IO_ReadW(reg_dx));
						di_index=(di_index+(Bitu)add_index) & add_mask;
						count--;

						if ((--CPU_Cycles) <= 0) break;
					} while (count != 0); break;
				case R_INSD:
					add_index<<=2;
					do {
						STRING_LIMIT_DST(4);
						PAGING_PrepareWrite(di_base+di_index,4);
						SaveMd(di_base+di_index,IO_ReadD(reg_dx));
						di_index=(di_index+(Bitu)add_index) & add_mask;
						count--;

						if ((--CPU_Cycles) <= 0) break;
					} while (count != 0); break;

				case R_STOSB:
					/* Countermeasures against code self-clearing in FD98.COM */
					{
						bool break_flag = true;
						if(count_left == 1) {
							count++;
							count_left = 0;
							break_flag = false;
						}
						do {
							STRING_HOST_RUN(false,uint8_t,reg_al,break_flag);
							if (do_seg_limits) {
								if (Segs.expanddown[es]) {
									if (di_index <= SegLimit(es)) {
										LOG(LOG_CPU,LOG_NORMAL)("Limit check %x <= %x (E) ES:DI",(unsigned int)di_index,(unsigned int)SegLimit(es));
										LOG(LOG_CPU,LOG_NORMAL)("Segment limit violation");
										throw GuestGenFaultException();
									}
								}
								else {
									if (((uint64_t)di_index+1ULL-1ULL) > (uint64_t)SegLimit(es)) {
										if (SegLimit(es) != EANoSegmentLimitMagic || CPU_SegLimitWrapFaults()) {
											LOG(LOG_CPU,LOG_NORMAL)("Limit check %x+%x-1 = %x > %x ES:DI",(unsigned int)di_index,(unsigned int)1U,
													(unsigned int)(di_index+1U-1U),(unsigned int)SegLimit(es));
											LOG(LOG_CPU,LOG_NORMAL)("Segment limit violation");
											throw GuestGenFaultException();
										}
									}
								}
							}

							SaveMb(di_base+di_index,reg_al);
							di_index=(di_index+(Bitu)add_index) & add_mask;
							count--;

							if ((--CPU_Cycles) <= 0 && break_flag) break;
						} while (count != 0); break;
					}
				case R_STOSW:
					add_index<<=1;
					do {
						STRING_HOST_RUN(false,uint16_t,reg_ax,true);
						if (do_seg_limits) {
							if (Segs.expanddown[es]) {
								if (di_index <= SegLimit(es)) {
									LOG(LOG_CPU,LOG_NORMAL)("Limit check %x <= %x (E) ES:DI",(unsigned int)di_index,(unsigned int)SegLimit(es));
									LOG(LOG_CPU,LOG_NORMAL)("Segment limit violation");
									throw GuestGenFaultException();
								}
							}
							else {
								if (((uint64_t)di_index+2ULL-1ULL) > (uint64_t)SegLimit(es)) {
									if (SegLimit(es) != EANoSegmentLimitMagic || CPU_SegLimitWrapFaults()) {
										LOG(LOG_CPU,LOG_NORMAL)("Limit check %x+%x-1 = %x > %x ES:DI",(unsigned int)di_index,(unsigned int)2U,
												(unsigned int)(di_index+2U-1U),(unsigned int)SegLimit(es));
										LOG(LOG_CPU,LOG_NORMAL)("Segment limit violation");
										throw GuestGenFaultException();
									}
								}
							}
						}

						StrSaveMw(di_base,di_index,reg_ax);
						di_index=(di_index+(Bitu)add_index) & add_mask;
						count--;

						if ((--CPU_Cycles) <= 0) break;
					} while (count != 0); break;
				case R_STOSD:
					add_index<<=2;
					do {
						STRING_HOST_RUN(false,uint32_t,reg_eax,true);
						if (do_seg_limits) {
							if (Segs.expanddown[es]) {
								if (di_index <= SegLimit(es)) {
									LOG(LOG_CPU,LOG_NORMAL)("Limit check %x <= %x (E) ES:DI",(unsigned int)di_index,(unsigned int)SegLimit(es));
									LOG(LOG_CPU,LOG_NORMAL)("Segment limit violation");
									throw GuestGenFaultException();
								}
							}
							else {
								if (((uint64_t)di_index+4ULL-1ULL) > (uint64_t)SegLimit(es)) {
									if (SegLimit(es) != EANoSegmentLimitMagic || CPU_SegLimitWrapFaults()) {
										LOG(LOG_CPU,LOG_NORMAL)("Limit check %x+%x-1 = %x > %x ES:DI",(unsigned int)di_index,(unsigned int)4U,
												(unsigned int)(di_index+4U-1U),(unsigned int)SegLimit(es));
										LOG(LOG_CPU,LOG_NORMAL)("Segment limit violation");
										throw GuestGenFaultException();
									}
								}
							}
						}

						SaveMd(di_base+di_index,reg_eax);
						di_index=(di_index+(Bitu)add_index) & add_mask;
						count--;

						if ((--CPU_Cycles) <= 0) break;
					} while (count != 0); break;

				case R_MOVSB:
					do {
						STRING_HOST_RUN(true,uint8_t,0,true);
						if (do_seg_limits) {
							if (Segs.expanddown[core.base_val_ds]) {
								if (si_index <= SegLimit(core.base_val_ds)) {
									LOG(LOG_CPU,LOG_NORMAL)("Limit check %x <= %x (E) DS:SI",(unsigned int)si_index,(unsigned int)SegLimit(core.base_val_ds));
									LOG(LOG_CPU,LOG_NORMAL)("Segment limit violation");
									throw GuestGenFaultException();
								}
							}
							else {
								if (((uint64_t)si_index+1ULL-1ULL) > (uint64_t)SegLimit(core.base_val_ds)) {
									if (SegLimit(core.base_val_ds) != EANoSegmentLimitMagic || CPU_SegLimitWrapFaults()) {
										LOG(LOG_CPU,LOG_NORMAL)("Limit check %x+%x-1 = %x > %x DS:SI",(unsigned int)si_index,(unsigned int)1U,
												(unsigned int)(si_index+1U-1U),(unsigned int)SegLimit(core.base_val_ds));
										LOG(LOG_CPU,LOG_NORMAL)("Segment limit violation");
										throw GuestGenFaultException();
									}
								}
							}

							if (Segs.expanddown[es]) {
								if (di_index <= SegLimit(es)) {
									LOG(LOG_CPU,LOG_NORMAL)("Limit check %x <= %x (E) ES:DI",(unsigned int)di_index,(unsigned int)SegLimit(es));
									LOG(LOG_CPU,LOG_NORMAL)("Segment limit violation");
									throw GuestGenFaultException();
								}
							}
							else {
								if (((uint64_t)di_index+1ULL-1ULL) > (uint64_t)SegLimit(es)) {
									if (SegLimit(es) != EANoSegmentLimitMagic || CPU_SegLimitWrapFaults()) {
										LOG(LOG_CPU,LOG_NORMAL)("Limit check %x+%x-1 = %x > %x ES:DI",(unsigned int)di_index,(unsigned int)1U,
												(unsigned int)(di_index+1U-1U),(unsigned int)SegLimit(es));
										LOG(LOG_CPU,LOG_NORMAL)("Segment limit violation");
										throw GuestGenFaultException();
									}
								}
							}
						}

						SaveMb(di_base+di_index,LoadMb(si_base+si_index));
						di_index=(di_index+(Bitu)add_index) & add_mask;
						si_index=(si_index+(Bitu)add_index) & add_mask;
						count--;

						if ((--CPU_Cycles) <= 0) break;
					} while (count != 0); break;
				case R_MOVSW:
					add_index<<=1;
					do {
						STRING_HOST_RUN(true,uint16_t,0,true);
						if (do_seg_limits) {
							if (Segs.expanddown[core.base_val_ds]) {
								if (si_index <= SegLimit(core.base_val_ds)) {
									LOG(LOG_CPU,LOG_NORMAL)("Limit check %x <= %x (E) DS:SI",(unsigned int)si_index,(unsigned int)SegLimit(core.base_val_ds));
									LOG(LOG_CPU,LOG_NORMAL)("Segment limit violation");
									throw GuestGenFaultException();
								}
							}
							else {
								if (((uint64_t)si_index+2ULL-1ULL) > (uint64_t)SegLimit(core.base_val_ds)) {
									if (SegLimit(core.base_val_ds) != EANoSegmentLimitMagic || CPU_SegLimitWrapFaults()) {
										LOG(LOG_CPU,LOG_NORMAL)("Limit check %x+%x-1 = %x > %x DS:SI",(unsigned int)si_index,(unsigned int)2U,
												(unsigned int)(si_index+2U-1U),(unsigned int)SegLimit(core.base_val_ds));
										LOG(LOG_CPU,LOG_NORMAL)("Segment limit violation");
										throw GuestGenFaultException();
									}
								}
							}

							if (Segs.expanddown[es]) {
								if (di_index <= SegLimit(es)) {
									LOG(LOG_CPU,LOG_NORMAL)("Limit check %x <= %x (E) ES:DI",(unsigned int)di_index,(unsigned int)SegLimit(es));
									LOG(LOG_CPU,LOG_NORMAL)("Segment limit violation");
									throw GuestGenFaultException();
								}
							}
							else {
								if (((uint64_t)di_index+2ULL-1ULL) > (uint64_t)SegLimit(es)) {
									if (SegLimit(es) != EANoSegmentLimitMagic || CPU_SegLimitWrapFaults()) {
										LOG(LOG_CPU,LOG_NORMAL)("Limit check %x+%x-1 = %x > %x ES:DI",(unsigned int)di_index,(unsigned int)2U,
												(unsigned int)(di_index+2U-1U),(unsigned int)SegLimit(es));
										LOG(LOG_CPU,LOG_NORMAL)("Segment limit violation");
										throw GuestGenFaultException();
									}
								}
							}
						}

						StrSaveMw(di_base,di_index,StrLoadMw(si_base,si_index));
						di_index=(di_index+(Bitu)add_index) & add_mask;
						si_index=(si_index+(Bitu)add_index) & add_mask;
						count--;

						if ((--CPU_Cycles) <= 0) break;
					} while (count != 0); break;
				case R_MOVSD:
					add_index<<=2;
					do {
						STRING_HOST_RUN(true,uint32_t,0,true);
						/* NTS: Some demoscene productions use VESA BIOS modes in bank switched mode, and then write
						 *      to it like a linear framebuffer through a segment with a limit the size of the bank
						 *      switching window. In a way it's similar to the page fault based way Windows 95 treats
						 *      bank switched ISA cards like a linear framebuffer.
						 *
						 *      This technique is also used by the Windows 3.1 S3 86C928 display driver, without which
						 *      Windows 3.1 will draw incorrectly, and BitBlt will contain garbage.
						 *
						 *      In order for these demos to correctly use VESA BIOS modes, this code MUST check segment
						 *      limits and throw a GP fault if exceeded, so that the demo code changes the active bank
						 *      to resolve the fault. Without this check, the demo will only draw on the top 64KB of
						 *      the screen and (depending on the implementation) may go as far as scribbling on the
						 *      VGA BIOS at C0000h and into the UMB and DOSBox private data area! */
						if (do_seg_limits) {
							if (Segs.expanddown[core.base_val_ds]) {
								if (si_index <= SegLimit(core.base_val_ds)) {
									LOG(LOG_CPU,LOG_NORMAL)("Limit check %x <= %x (E) DS:SI",(unsigned int)si_index,(unsigned int)SegLimit(core.base_val_ds));
									LOG(LOG_CPU,LOG_NORMAL)("Segment limit violation");
									throw GuestGenFaultException();
								}
							}
							else {
								if (((uint64_t)si_index+4ULL-1ULL) > (uint64_t)SegLimit(core.base_val_ds)) {
									if (SegLimit(core.base_val_ds) != EANoSegmentLimitMagic || CPU_SegLimitWrapFaults()) {
										LOG(LOG_CPU,LOG_NORMAL)("Limit check %x+%x-1 = %x > %x DS:SI",(unsigned int)si_index,(unsigned int)4U,
												(unsigned int)(si_index+4U-1U),(unsigned int)SegLimit(core.base_val_ds));
										LOG(LOG_CPU,LOG_NORMAL)("Segment limit violation");
										throw GuestGenFaultException();
									}
								}
							}

							if (Segs.expanddown[es]) {
								if (di_index <= SegLimit(es)) {
									LOG(LOG_CPU,LOG_NORMAL)("Limit check %x <= %x (E) ES:DI",(unsigned int)di_index,(unsigned int)SegLimit(es));
									LOG(LOG_CPU,LOG_NORMAL)("Segment limit violation");
									throw GuestGenFaultException();
								}
							}
							else {
								if (((uint64_t)di_index+4ULL-1ULL) > (uint64_t)SegLimit(es)) {
									if (SegLimit(es) != EANoSegmentLimitMagic || CPU_SegLimitWrapFaults()) {
										LOG(LOG_CPU,LOG_NORMAL)("Limit check %x+%x-1 = %x > %x ES:DI",(unsigned int)di_index,(unsigned int)4U,
												(unsigned int)(di_index+4U-1U),(unsigned int)SegLimit(es));
										LOG(LOG_CPU,LOG_NORMAL)("Segment limit violation");
										throw GuestGenFaultException();
									}
								}
							}
						}

						SaveMd(di_base+di_index,LoadMd(si_base+si_index));
						di_index=(di_index+(Bitu)add_index) & add_mask;
						si_index=(si_index+(Bitu)add_index) & add_mask;
						count--;

						if ((--CPU_Cycles) <= 0) break;
					} while (count != 0); break;

				case R_LODSB:
					do {
						STRING_LIMIT_SRC(1);
						reg_al=LoadMb(si_base+si_index);
						si_index=(si_index+(Bitu)add_index) & add_mask;
						count--;

						if ((--CPU_Cycles) <= 0) break;
					} while (count != 0); break;
				case R_LODSW:
					add_index<<=1;
					do {
						STRING_LIMIT_SRC(2);
						reg_ax=StrLoadMw(si_base,si_index);
						si_index=(si_index+(Bitu)add_index) & add_mask;
						count--;

						if ((--CPU_Cycles) <= 0) break;
					} while (count != 0); break;
				case R_LODSD:
					add_index<<=2;
					do {
						STRING_LIMIT_SRC(4);
						reg_eax=LoadMd(si_base+si_index);
						si_index=(si_index+(Bitu)add_index) & add_mask;
						count--;

						if ((--CPU_Cycles) <= 0) break;
					} while (count != 0); break;

				case R_SCASB:
					{
						uint8_t val2;
						do {
							STRING_LIMIT_DST(1);
							val2=LoadMb(di_base+di_index);
							di_index=(di_index+(Bitu)add_index) & add_mask;
							count--;

							if ((--CPU_Cycles) <= 0) break;
							if ((reg_al==val2)!=core.rep_zero) break;
						} while (count != 0);
						CMPB(reg_al,val2,LoadD,0);
					}
					break;
				case R_SCASW:
					add_index<<=1;
					{
						uint16_t val2;
						do {
							STRING_LIMIT_DST(2);
							val2=StrLoadMw(di_base,di_index);
							di_index=(di_index+(Bitu)add_index) & add_mask;
							count--;

							if ((--CPU_Cycles) <= 0) break;
							if ((reg_ax==val2)!=core.rep_zero) break;
						} while (count != 0);
						CMPW(reg_ax,val2,LoadD,0);
					}
					break;
				case R_SCASD:
					add_index<<=2;
					{
						uint32_t val2;
						do {
							STRING_LIMIT_DST(4);
							val2=LoadMd(di_base+di_index);
							di_index=(di_index+(Bitu)add_index) & add_mask;
							count--;

							if ((--CPU_Cycles) <= 0) break;
							if ((reg_eax==val2)!=core.rep_zero) break;
						} while (count != 0);
						CMPD(reg_eax,val2,LoadD,0);
					}
					break;

				case R_CMPSB:
					{
						uint8_t val1,val2;
						do {
							STRING_LIMIT_SRC(1);
							STRING_LIMIT_DST(1);
							val1=LoadMb(si_base+si_index);
							val2=LoadMb(di_base+di_index);
							si_index=(si_index+(Bitu)add_index) & add_mask;
							di_index=(di_index+(Bitu)add_index) & add_mask;
							count--;

							if ((--CPU_Cycles) <= 0) break;
							if ((val1==val2)!=core.rep_zero) break;
						} while (count != 0);
						CMPB(val1,val2,LoadD,0);
					}
					break;
				case R_CMPSW:
					add_index<<=1;
					{
						uint16_t val1,val2;
						do {
							STRING_LIMIT_SRC(2);
							STRING_LIMIT_DST(2);
							val1=StrLoadMw(si_base,si_index);
							val2=StrLoadMw(di_base,di_index);
							si_index=(si_index+(Bitu)add_index) & add_mask;
							di_index=(di_index+(Bitu)add_index) & add_mask;
							count--;

							if ((--CPU_Cycles) <= 0) break;
							if ((val1==val2)!=core.rep_zero) break;
						} while (count != 0);
						CMPW(val1,val2,LoadD,0);
					}
					break;
				case R_CMPSD:
					add_index<<=2;
					{
						uint32_t val1,val2;
						do {
							STRING_LIMIT_SRC(4);
							STRING_LIMIT_DST(4);
							val1=LoadMd(si_base+si_index);
							val2=LoadMd(di_base+di_index);
							si_index=(si_index+(Bitu)add_index) & add_mask;
							di_index=(di_index+(Bitu)add_index) & add_mask;
							count--;

							if ((--CPU_Cycles) <= 0) break;
							if ((val1==val2)!=core.rep_zero) break;
						} while (count != 0);
						CMPD(val1,val2,LoadD,0);
					}
					break;

				default:
					LOG(LOG_CPU,LOG_ERROR)("Unhandled string op %d",type);
			}

			/* Clean up after certain amount of instructions */
			reg_esi&=(~add_mask);
			reg_esi|=(si_index & add_mask);
			reg_edi&=(~add_mask);
			reg_edi|=(di_index & add_mask);
			if (TEST_PREFIX_REP) {
				count+=count_left;
				reg_ecx&=(~add_mask);
				reg_ecx|=(count & add_mask);

				/* if the count is still nonzero, then there is still work to do and the
				 * instruction has not finished executing---it needs to be restarted.
				 * if the string op was REP CMPSB or REP SCASB then it also matters
				 * whether the ZF flag matches the REP condition on whether or not we
				 * restart the instruction. */
				if (count != 0) {
					if (type < R_SCASB) {
						/* if count != 0 then restart the instruction */
						LOADIP;
					}
					else {
						/* if ZF matches the REP condition, restart the instruction */
						if ((get_ZF()?1:0) == (core.rep_zero?1:0)) {
							LOADIP;
						}
					}
				}
			}
		}
		catch (GuestPageFaultException &pf) {
			(void)pf;
			/* Clean up after certain amount of instructions */
			reg_esi&=(~add_mask);
			reg_esi|=(si_index & add_mask);
			reg_edi&=(~add_mask);
			reg_edi|=(di_index & add_mask);
			if (TEST_PREFIX_REP) {
				count+=count_left;
				reg_ecx&=(~add_mask);
				reg_ecx|=(count & add_mask);
			}

			/* rethrow the exception.
			 * NOTE: this means the normal core has no chance to execute SAVEIP, therefore
			 *       when the guest OS has finished handling the page fault the instruction
			 *       pointer will come right back to the string op that caused the fault
			 *       and the string op will restart where it left off. */
			throw;
		}
#if defined(CORE_EA_NONE)
		catch (const CoreSegLimitFault &f) {
			(void)f;
			/* store the progress, as for a page fault, then let the core loop raise the exception */
			reg_esi&=(~add_mask);
			reg_esi|=(si_index & add_mask);
			reg_edi&=(~add_mask);
			reg_edi|=(di_index & add_mask);
			if (TEST_PREFIX_REP) {
				count+=count_left;
				reg_ecx&=(~add_mask);
				reg_ecx|=(count & add_mask);
			}
			throw;
		}
#endif
		catch (GuestGenFaultException &pf) {
			(void)pf;
			/* Clean up after certain amount of instructions */
			reg_esi&=(~add_mask);
			reg_esi|=(si_index & add_mask);
			reg_edi&=(~add_mask);
			reg_edi|=(di_index & add_mask);
			if (TEST_PREFIX_REP) {
				count+=count_left;
				reg_ecx&=(~add_mask);
				reg_ecx|=(count & add_mask);
			}

			/* rethrow the exception.
			 * NOTE: this means the normal core has no chance to execute SAVEIP, therefore
			 *       when the guest OS has finished handling the page fault the instruction
			 *       pointer will come right back to the string op that caused the fault
			 *       and the string op will restart where it left off. */
			throw;
		}
	}
}

