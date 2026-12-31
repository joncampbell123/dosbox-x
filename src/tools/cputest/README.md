# CPU core test programs

Small DOS .COM programs that compare the DOSBox-X CPU cores (normal, dynamic_x86, dynamic_rec)
with each other and with real CPUs. Most of them fold their results into one checksum or one
line per case, so two runs are compared by the md5 of the output.

* `build.sh [outdir]` generates the .asm files and assembles them with nasm (default `./out`).
* `run.sh [dosbox-x] [bench]` builds into a temporary directory, runs each program on normal,
  dynamic_x86 and dynamic_rec with cputype=486 and pentium, and prints the line count and the
  first 8 hex digits of the output's md5 (CR removed). IOS and STF run with
  `use dynamic core with paging on=true`: without it the dynamic cores push an old EIP in fault frames. `bench` also times the loops in `bench/`.

| Program | Generator | Tests | Needs |
|---|---|---|---|
| BTV | gen_setcc_bt.py | SETcc after ALU ops, BT/BTS/BTR/BTC (register, memory, bit offsets past the operand), BSF/BSR flags | 386 |
| LZG | gen_lazyflags.py | the 16 conditions right after an instruction vs. after PUSHFD/POPFD; prints only mismatches (names in lzg-names.txt) | 386 |
| ADS8/16/32 | gen_flagedge.py | ADC/SBB with CF 0/1 on edge values, all 16 SETcc | 386 |
| SHS8/16/32 | gen_flagedge.py | SHL/SHR/SAR by CL 1-31 on edge values | 386 |
| IDN8/16/32 | gen_flagedge.py | INC/DEC/NEG with CF 0/1 | 386 |
| RMW | gen_rmw.py | ADC/SBB/RCL/RCR to memory: plain data, across a 4 KB boundary, on the code page | 386 |
| PFW | gen_rmwpage.py | the same on a read-only page (paging, CR0.WP), #PF counted; the last 48 lines are BTS/BTR/BTC | 486, real mode |
| STR | gen_strings.py | REP MOVS/STOS: sizes, a16/a32, DF, overlaps, page crossings, 16-bit wrap, code page, small counts | 386 |
| SLM | gen_strlimit.py | REP MOVS/STOS near the limit of expand-up/down segments, #GP and partial progress | 386, real mode |
| SLO | gen_seglimop.py | ModR/M memory operands (1 to 8 bytes, reads, writes, ADD, BT/BTS/BTR) and PUSH/POP around the limits of expand-up/down segments in protected mode; prints the number of cases, of #GP, and of wrong results (must be 0000) | 486, real mode |
| ROTNOP | gen_rotnop.py | rotates and shifts to a read-only page whose count changes nothing (CL=0, 32, RCL/RCR byte by 9/18/27, ...) | 486, real mode |
| IDL | gen_idle.py | loops waiting on the BIOS tick: A latches the PIT right after each tick (timer interrupt latency, "A ok" if all are small), B counts loop passes per tick (speed), C has two more idle loop forms | 386 |
| IOS | gen_iostring.py | INS/OUTS (byte, word, dword; with and without REP, both directions, a16/a32, FS override) on the VGA palette ports, with paging: across not-present and read-only pages (no byte read from the port may get lost), around segment limits, and INS into the next instruction. | 486 + VGA, real mode |
| STF | gen_stackframe.py | PUSHA/POPA/PUSHAD/POPAD, LEAVE and PUSHF/POPF with paging, in ring 0 and ring 3: across not-present and read-only pages, around the stack limits (16-bit and 32-bit stacks, expand-up and expand-down), SP wrapping around, PUSHA and PUSHF onto the code page and the next instruction; ESP at each fault | 486, real mode |
| PFSWITCH | pfswitch.asm (not generated) | page faults whose handler maps the page, takes three others away and continues the other of two ring 3 tasks, so the faulting instruction restarts after faults of the other task: stack instructions, ENTER/LEAVE, far calls, segment loads, string instructions, read-modify-write and x87 loads and stores across page boundaries; the checksums of both tasks and `faults ok`. | 486 + FPU, real mode |
| PFAGAIN | pfagain.asm (not generated) | page faults of the BIOS (INT 16h, called in V86 mode) whose handler returns the first time without having mapped the page, as Windows 98 does it: the access has to fault again. 4 lines, PASS (7eaf909d), on all cores and CPU types and under KVM; DOSBox-X ended with "PF queue overrun" before 2026-12-30 | 386 |
| EIPCARRY | eipcarry.asm (not generated) | REP STOSD interrupted at the end of a time slice, in 32-bit code just past a 64 KB boundary, in a block that ends with a 66h prefix: must continue at the same EIP; prints PASS | 386, real mode |
| LOCKPAGE | lockpage.asm (not generated) | an instruction with a LOCK prefix split at each of its bytes over a page boundary, with the second page not present: number of faults, EIP and CR2 at each, result. The page is taken away with INVLPG [disp32]; prints PASS | 486, real mode |
| PRIVOP | privop.asm (not generated) | LGDT, LIDT, INVLPG, LLDT, LTR, LMSW, CLTS and the undefined forms of the opcode groups 0F 00, 0F 01, 0F BA, FE and FF, BT and BTS in a read-only segment, RDMSR and WRMSR, at CPL 0 and then at CPL 3 from the same code page; one line each, `-` no exception, `U` #UD, `G` #GP: `------GUUUUUUUU-------UU-G--` and `GGGGGGGUUUUUUUU-G----GUU-GGG` (the last two are `UU` on a 486, not under KVM), also on core=full and under KVM | 486, real mode |
| PAGELINK | pagelink.asm (not generated) | code that continues on another page (an instruction across the boundary, falling through, JMP, CALL, Jcc, LOOP) while the program maps one of two pages there, or none; the same first page at two linear addresses; flags that only the code on the second page uses; prints PASS | 486, real mode |
| JMPNULL | jmpnull.asm (not generated) | far calls and far returns to code at 0000:0000: an empty slot in the table of jump targets of the dynamic cores must not match linear address 0, which crashed DOSBox-X on December 16 to 31, 2026; prints PASSED | 8086, real mode |
| SMCCROSS | smccross.asm (not generated) | writes to the constants of instructions that follow in the same translated block, with a page boundary in between, as in the decompressor of Martian Memorandum; prints FFEFFFEFFFEF (the dynamic cores had 1234 first before December 31, 2026) | 8086, real mode |
| FPUSWTCH | fpuswtch.asm (not generated) | x87 values that one core makes and another one uses: the instructions with TF set run on the normal core, the others in the host's FPU on dynamic_x86. Prints PASSED (before December 31, 2026, dynamic_x86 of the Visual Studio builds failed in step 1) | 8087, real mode |
| X87PTR | x87ptr.asm (not generated) | the x87 instruction and operand pointers and FOP stored by FNSTENV and FNSAVE after FNINIT, FLDENV and FRSTOR, 16-bit and 32-bit formats; 11 lines, 70b6d387, the same on all cores and under KVM | 387 |
| X87POST | x87post.asm (not generated) | overflow, underflow and precision exceptions that are not masked: the result in the register or in memory, the status and tag words and the stack after 40 instructions with 8 control words, in real mode with CR0.NE set. 320 lines, d8151605 with cputype=opteron, the same on all cores and under KVM (AMD host); bddd3557 with the others, where FPREM of a denormal by infinity raises no underflow. A Pentium MMX differs from that only in the rounding of FSIN of a small number (8 lines, `hw-pentium-mmx/`) | 486 |
| X87WAIT | x87wait.asm (not generated) | where an x87 exception that is not masked comes (#MF): at the next x87 or MMX instruction that waits, not at the instruction that has it; 30 x87 instructions and 12 MMX ones, with the exception from the same block, from another one and from an FLDCW, in real mode and 16-bit protected mode. 180 lines, 23baff8e, on all cores; with MMX 252 lines, 39311664, on all cores and under KVM, where the instruction pointer and opcode in the last two columns can differ (columns 1 to 8 are the same on AMD and Intel hosts) | 486, pentium_mmx |
| X87IRQ | x87irq.asm (not generated) | x87 exceptions that are not masked with CR0.NE clear: the CPU stops at the next x87 instruction that waits until IRQ 13 comes; how many interrupts, where, the status word there and after the case. The handler writes to port F0h and runs an x87 instruction before FNCLEX, or leaves the exception to the program. 17 cases twice, some with an exception that FLDCW or FLDENV unmasks, real mode. 34 lines, 25ddf691, the same on all cores, under KVM (AMD and Intel hosts) and on a real Pentium MMX | 386 |
| X87INT2 | x87int2.asm (not generated) | the BIOS handler of IRQ 13 (INT 75h) with CR0.NE clear: an x87 exception that is not masked reaches INT 2, with both PICs done and AX unchanged, also when INT 2 leaves the exception pending or is not hooked. Real mode. 5 lines, d3b6478e, the same on all cores, under KVM (AMD and Intel hosts) and on a real Pentium MMX with its own BIOS | 386 |
| X87CMP | x87cmp.asm (not generated) | the status word and flags after compares and FPREM with an invalid or denormal exception that is not masked, and with all masked: NaNs, empty registers, unsupported numbers, denormals. 36 lines, d65935c0, the same on all cores, under KVM and on a real Pentium MMX; with FCOMI and FUCOMI 60 lines, e90e6e42, on all cores and under KVM (cputype=opteron) | Pentium |
| X87RC | x87rc.asm (not generated) | FADD, FSUB, FSUBR, FMUL, FDIV, FDIVR and FSQRT of random doubles with 53 bits of precision in the four rounding directions. 28 lines, f717d705, the same on all cores, and with "fpu precision" double and extended on an ARM host (Apple M1) |
| X87LAST | x87last.asm (not generated) | which x87 instructions update the instruction and operand pointers and FOP: 33 instructions and addressing forms, sequences in one block (several FNSTENV, segment registers that change, control instructions, a loop), in real mode and in 16-bit and 32-bit protected mode, with all exceptions masked and with zero divide unmasked. 200 lines, fbe58bf5, the same on all cores and under KVM | 486 |
| CMOV | cmov.asm (not generated) | CMOVcc: every condition with all 32 combinations of CF, PF, ZF, SF and OF, 16-bit and 32-bit, register and memory; CMPXCHG8B: equal and different values, flags, LOCK, invalid forms; both past the segment limit. all cores give the same as KVM (55 5d85c42d with ppro_slow and later), except core=simple, which has no segment limit checks | 486; prints UD for a missing instruction. run.sh uses cputype=486, pentium and ppro_slow |
| CMOVSEQ | gen_cmovseq.py | 600 random sequences of CMOVcc, BSWAP, CMPXCHG, XADD, SETcc and Jcc between instructions that set the flags, 8-bit, 16-bit and 32-bit, registers and memory: what the dynamic cores know of the last flags. `gen_cmovseq.py OUTDIR seed` makes others. 600 lines, d4ea97ed on all cores and under KVM | ppro_slow, real mode |
| MEDIASEQ | gen_mediaseq.py | 500 random sequences of MMX, SSE, SSE2, x87 and integer instructions with SETcc, CMOVcc and Jcc: registers, MXCSR, flags and memory. `gen_mediaseq.py OUTDIR seed` makes others. The same on all cores and as under KVM (500 39e8a575 with seed 1) | SSE2, real mode |
| MEDIAMOV | gen_mediaseq.py | the same with mostly moves, shuffles, logic, integer arithmetic and shifts (`gen_mediaseq.py OUTDIR seed moves`), for the translation to NEON in core_dynrec/dyn_media_neon.h. 500 9f667c8d with seed 1 | SSE2, real mode |
| MEDIAFP | gen_mediaseq.py | the same with mostly SSE and SSE2 arithmetic (`gen_mediaseq.py OUTDIR seed arith`): ordinary and special numbers, results near the smallest normal number, conversions with numbers near their limits, COMISS, several values of MXCSR. The same on core=kvm (Zen 4). 500 92035196 with seed 1 | SSE2, real mode |
| MEDIARCP | gen_mediaseq.py | MEDIAFP with RCPPS, RCPSS, RSQRTPS and RSQRTSS (`gen_mediaseq.py OUTDIR seed rcp`). 500 15326399 with seed 1; KVM differs, the host has its own approximations | SSE2, real mode |
| MEDIASS3 | gen_mediaseq.py | MEDIAFP with HADDPS, HSUBPS, ADDSUBPS, ROUNDPS, DPPS and the PD, SS and SD forms, also dot products with sums that are too large or denormal (`gen_mediaseq.py OUTDIR seed sse3`). 500 2aa516b7 with seed 1, also on core=kvm (Zen 4) | SSE4.1, real mode |
| MMXSTATE | mmxstate.asm (not generated) | the x87 status word after a change to MMX state by CVTPI2PS, CVTPD2PI and so on, and after FNCLEX. 2 lines, 47ae5a4f, also on core=kvm (Zen 4) | SSE2, real mode |
| XMIX | xmix.asm (not generated) | x87 and MMX instructions that share their registers, in both directions, with and without EMMS: 40 checksums of results, status words and FNSAVE images. 40 lines, c23a3c8b, also on core=kvm (Zen 4) | MMX, real mode |
| NEWOPS | newops.asm (not generated) | which of XADD, CMPXCHG (8, 16, 32 bits, register and memory), BSWAP and CMOVcc raise #UD, one line with U or a dot for each: all on a 386, 32-bit CMPXCHG and CMOVcc with 486old, CMOVcc up to the Pentium | 386, real mode |
| VMOPS | vmops.asm (not generated) | which virtualization instructions of Intel and AMD, MONITOR and MWAIT raise #UD, one line with a U or a dot for each, M if the instruction was changed in memory: all have to be U. On core=kvm the host's own hypercall (VMMCALL, the second, on AMD, VMCALL, the first, on Intel) is a dot, KVM returns an error in EAX | 386, real mode |
| MEDIASMC | mediasmc.asm (not generated) | MMX and SSE stores that change the instructions right after them, which have to run in their new form: 9 times F6A4 (9 e2c14d7c) on all cores | Pentium III, real mode |
| X87SMC | x87smc.asm | x87 stores (FST, FIST, FBSTP, FNSTCW, FNSTSW of all sizes) that change the instruction right after them: the new one has to run. The same on all cores and as under KVM (13 946d9040) | 686, real mode |
| CX8PAGE | cx8page.asm (not generated) | CMPXCHG8B and CMPXCHG r/m32 on read-only and not present pages and across the boundary of two pages, equal and different values: number of faults, error code, CR2, memory at the fault, result, dirty bits. The same as under KVM (60 36772a3f) | Pentium, real mode |
| PFERR | pferr.asm (not generated) | the error code of page faults for 113 instructions with a memory operand, on a not present and on a read-only page: a write for those that read and then write (ADD, XCHG, INC, shifts, BTS, ...), a read for the others; 16-bit addresses, SIB forms, bit offsets, operands across two pages, a code fetch, MMX and SSE loads and stores. Then results (memory, register, flags) of ARPL, of shifts by 0 and 32, and of CMPXCHG. The same as under KVM on all cores (171 786da775 with pentium_iii and later, 495eb5c4 with ppro_slow, 2d0a473d with pentium_mmx, 3beacc4c with 486) | 486, real mode |
| SYSENT | sysent.asm (not generated) | INVD, WBINVD, RDPMC, SYSENTER and SYSEXIT at CPL 0 and CPL 3, one character per instruction as in PRIVOP; if the CPU has SYSENTER, also CS, SS, ESP and the flags after 50 SYSENTER and SYSEXIT. pentium_ii and later: 12512723, as under KVM; ppro_slow and pentium_mmx ed4740e7, pentium 81478c98, 486 772eeacf, 386 5d01e7f7 (KVM has SYSENTER with every cputype) | real mode |
| LTRSEL | ltrsel.asm (not generated) | LLDT and LTR with null, wrong, not present, busy and valid selectors: the exception and its error code, then STR, SLDT and the access byte of the descriptor. 44 lines, 87295e4d, the same on all cores and under KVM | 386, real mode |
| DTLIMIT | dtlimit.asm (not generated) | 16 instructions that read a descriptor at the end of the GDT, IDT or LDT, with a table limit that cuts it off at different bytes; then the LDT register after task switches (JMP, CALL and IRET, virtual 8086 tasks) with and without an LDT. 25 lines, 104268d2, the same on all cores and under KVM | 386, real mode |
| TSFAULT | tsfault.asm (not generated) | task switches (JMP, CALL, INT, an exception through a task gate) to a TSS with an invalid LDT, CS, SS or data segment selector: the exception in the new task, its error code, the saved CS:EIP, the task register, the LDT register and CR0.TS; then a #TS handler that is a task and corrects the TSS. 34 lines, ed6dbe02 on all emulated cores, as the Intel and AMD manuals say. Not for core=kvm: KVM raises other exceptions and does not finish the test | 386, real mode |
| TSSBAD | tssbad.asm (not generated) | task switches to an invalid TSS: busy or not, null selector, beyond the limit, in the LDT, not a TSS, not present, too short; with JMP, CALL, task gates (also from CPL 3), INT, an exception, IRET, and a call gate to a TSS. 11 lines, fae581a0 on all emulated cores. Under KVM JMP, CALL, IRET and the call gate give the same, but it does not finish at the short TSS | 386, real mode |
| BADDESC | baddesc.asm (not generated) | invalid descriptors as code segment, stack segment and gate of INT, an exception, interrupts in virtual 8086 mode (32-bit and 16-bit gate), far JMP, CALL, call gates, RETF and IRET: exception, error code, saved CS:EIP and SS:ESP. 27 lines, 00119c89 on all cores, also under KVM | 386, real mode |
| TSSLIM | tsslim.asm (not generated) | the limit of the TSS when an interrupt, an exception or a call gate reads SS:ESP of level 0, 1 or 2 from it, 32-bit and 16-bit TSS: #TS with the selector of the TSS if SS is not completely within the limit. 16 lines, cf4265e5 on all cores, also under KVM | 386, real mode |
| IOLIM | iolim.asm (not generated) | the I/O permission bitmap and the limit of the TSS: IN, OUT, INS and OUTS at CPL 3, IN in virtual 8086 mode, bitmap offsets, 16-bit TSS, and the interrupt redirection bitmap with CR4.VME. 28 lines, adca177c on all cores, also under KVM; 25 lines, 657d811b if the CPU has no VME | 386, real mode |
| P4SYS | p4sys.asm (not generated) | the system side of cputype=pentium_4: reserved bits of CR0, CR3, CR4 and the PDPTEs; page tables with PAE (4 KB and 2 MB pages, not present, read only, supervisor, reserved bits; read and write at CPL 0 and 3, CR0.WP clear and set: error code, CR2, accessed and dirty bits); global pages; MTRRs, PAT, machine check and unknown MSRs; RDTSC with CR4.TSD, RDPMC, DR4/DR5 and I/O breakpoints with CR4.DE. 70 lines, 8e02789b on all emulated cores. Under KVM on an AMD host three lines differ: a reserved bit in a PDPTE is not checked when CR3 is loaded, the host has other performance counters, and I/O that KVM passes to DOSBox-X does not trigger breakpoints. opteron: 2f7cd3b9 (it has 40 bits of physical address, four counters and five banks of machine check registers), under KVM 56fe934b | 386; prints a message without PAE |
| PAE | pae.asm (not generated) | the page directory pointers (PDPTEs) of PAE: they are loaded by writes to CR3, CR0 and CR4 and by task switches and not read from memory after that; reserved bits in them (#GP, also in a task switch, which then stays in the old task); with more than 4 GB of memory also data, a page table and code that changes itself above 4 GB. ea421db1 with 16 MB, ce01c624 with 5000 MB on all emulated cores, d03e0e8c on CPU types without PAE and with "enable pae=false". Under KVM on an AMD host 056cce3b and b7bd6539: with nested paging these CPUs read the PDPTEs from memory each time, and "enable pae=false" only changes CPUID (14148d84). opteron with 16 MB: 8517cf5a (bits 36 to 39 are not reserved), under KVM 508c9d5c | 386; plain DOS, uses 60000h-68FFFh |
| NX | nx.asm (not generated) | the NX (no execute) bit of PAE with "enable nx=true", which run.sh sets: CPUID, EFER.NXE and its reserved bits; NX in the entries of 4 KB and 2 MB pages, bit 63 as a reserved bit while NXE is clear; the error code, CR2 and EIP of the faults of instruction fetches at CPL 0 and 3, also for pages that are not present, supervisor pages and reserved bits; instructions that go into the next page; jumps, RET and falling through from code that ran often into a page that became NX; code written through a second address that is NX. fea25b56 on all emulated cores and under KVM (AMD host), e1329a87 without NX. opteron has NX without the option, with the same result | 386; plain DOS, uses 60000h-68FFFh |
| TLBUP | tlbup.asm (not generated) | page table entries that give more rights than before, without INVLPG: read-only to writable, supervisor to user page. The TLB has the old entry, but before the CPU reports a page fault it reads the page tables again, so nothing may fault. 4 KB, 4 MB and 2 MB pages, with and without PAE, CPL 0 and 3, byte, word, doubleword, unaligned, ADD and read; entries that do not change must fault. afa393c4 (pentium, without PAE: f8fe0aaf) on all emulated cores and under KVM (AMD host) | Pentium (PAE: Pentium Pro); plain DOS, uses 60000h-67FFFh |
| UDF1-4 | gen_undef.py | raw flags left undefined by the manuals, each case from all flags clear and all set: MUL/IMUL, BT*, BSF/BSR (UDF1); SHL/SHR/SAR by CL 0-33 (UDF2); ROL/ROR/RCL/RCR by CL 0-33, SHLD/SHRD (UDF3); DAA/DAS/AAA/AAS for all AL, AAM/AAD (UDF4) | 386 |
| CPUINFO | gen_cpuinfo.py | which of EFLAGS.AC/ID toggle, CPUID leaves 0-3 and 80000000h-80000008h, CR0 | 386 |
| LJC1-7 | gen_lazyjcc.py | Jcc after an ALU op or INC/DEC that follows another flag-setting op in the same block (all 16 conditions, flags after the op); LJC5/6 with MOV/LEA/PUSH/POP before the Jcc, LJC7 INC/DEC of a dword in memory | 386 |
| FPC | gen_fpuconv.py | x87 FST dword of scaled quotients in all four rounding modes (rounding, overflow, underflow, zero; stored bits and C1/PE/UE/OE/IE), and FLD dword (all bit patterns), FILD dword/word stored with FSTP qword | 386 + FPU |
| FPA | gen_fpuarith.py | x87 FADD/FSUB/FSUBR/FMUL/FDIV/FDIVR, register and memory (dword) forms, on every pair of special operands (zero, -0, infinities, QNaN, SNaN, huge, tiny, subnormal, denormal float), exceptions masked: result and status word; FLD ST(i) from a valid register, onto a full stack, from an empty one | 386 + FPU |
| VGW | gen_vgawrite.py | writes to chained VGA memory (mode 13h): REP STOSB/W/D and REP MOVSB/W/D from RAM, both directions, odd offsets, counts across 4 KB pages, and MOV byte/word/dword stores in a loop; a checksum of the 64 KB window read back after each | 386 + VGA |
| MLF | gen_mulflags.py | MUL/IMUL r/m32 and IMUL r32,r/m32(,imm) on random operands, with CF/OF read after them (SETC/SETO, PUSHFD) and with an instruction setting all flags after them (the dynamic core drops the multiply's flags then): products and CF/OF | 386 |
| SMD | gen_smcdisp.py | a loop that rewrites the displacements of memory operands in its own block before running them: [disp16] read and write, [bx+disp16], [bp+disp16], a32 [disp32] | 386 |
| MMX | gen_mmx.py | every MMX, SSE and SSE2 opcode of core_normal/prefix_0f_mmx.h without a prefix and with 66h, F2h, F3h, each with a register and a memory operand: a checksum of the registers, memory, flags, MXCSR and the FPU tag word, or of the exception. Then EMMS, FXSAVE/FXRSTOR, prefix orders, operands past the segment limit, alignment. All of it normally, with CR0.TS and with CR0.EM set, and with 11 other MXCSR values (rounding modes, FTZ, unmasked exceptions, #XM) | 386; prints "no MMX" without MMX. run.sh uses cputype=pentium_mmx and k6_2 (521 lines, 8bc04a17), pentium_iii (2435, 334e4f20, or bfcde304 with "enable sse2=false") and pentium_4 (2435, 0a8feab1), the same on all cores. KVM differs in what the host's CPU has more of (SSE3, SSE4a, DAZ), in EMMS with a 66h, F2h or F3h prefix (#UD there) and in RCPPS and RSQRTPS, which are approximations |
| SSE4 | gen_mmx.py | the same for SSE3, SSSE3, SSE4.1, SSE4.2, CRC32, POPCNT and FISTTP: every opcode of 0F 38 00-42h and 0F 3A 08-42h, the string instructions with the implicit and explicit lengths (each immediate with one of the four; `gen_mmx.py OUTDIR --all`: with all of them, 10373 lines, fc08983b on core=normal and under KVM), CRC32 and POPCNT with other prefixes. 4997 lines, 124d525a on all cores but simple, which has no segment limits, and under KVM on a Zen 4 host | cputype=core_i7 |
| 3DNOW | gen_3dnow.py | the 21 3DNow! instructions of the K6-2, the five that came with the Athlon (cputype=opteron), FEMMS and PREFETCH/PREFETCHW: results from exact fractions are in the program, which prints "ok" or "wrong" (rounding, saturation, the limits of the 14 and 15 bit estimates, the results after the Newton steps), register and memory operands, unknown suffixes, CR0.TS and CR0.EM. k6_2: 45 lines, 36e6d41b on all cores and under KVM. opteron: 50 lines, 4c072ff6. Without 3DNow! (k6 and others) 27 lines, 991c26d1 | 386 |
| NOFPU | nofpu.asm (not generated) | `fpu=false`, which run.sh sets: x87 instructions do nothing (`x87 none`), and WAIT never ends on an 8086 while interrupts still come (`wait hangs`; `wait goes on` from the 80186 on and with the V20). Not for core=kvm, where the FPU is that of the host | 8086 |
| STEPTIME | steptime.asm (not generated) | the time while a program is single stepped: PIT channel 0 read without, with and without the trap flag must come in this order. 1 line, PASS (32c0be4f), on all cores and CPU types and under KVM; about 1900 of 3000 reads were up to 1 ms late before 2026-12-30 (not under KVM) | 8086 |
| HPETTIME | hpettime.asm (not generated) | the same with the counter of the HPET (`hpet=true`, `acpi=2.0`, which run.sh sets) for an x87 load from the HPET (the KVM core has it run by an emulated core), with the trap flag, and with a data breakpoint in the debug registers. 3 lines, all PASS (c15894a4), on all cores and under KVM (run that by hand) | 386 + FPU + HPET, real mode |
| WEITEK | gen_weitek.py | the Weitek 3167 (cputype=386) and 4167 (486) with weitek=true, which run.sh sets: about 5300 writes and reads, random instructions with ordinary and special numbers in single and double precision, all rounding modes, compares, conversions, the context register and misaligned accesses. The expected results in the program are from exact fractions. Then REP STOSD and REP MOVSD to and from the registers and IRQ 13 for a division by zero. Prints the first wrong results (number, address, result, expected), then the number of cases and of errors: 000014C4 00000000 with seed 1 (`gen_weitek.py OUTDIR seed` makes others), also on core=kvm | 386, real mode |
| K6SYS | k6sys.asm (not generated) | the system side of cputype=k6 and k6_2: CPUID with the extended leaves, MSRs, CR4 bits, DR4 with CR4.DE, RDPMC, SYSENTER and CMOV (#UD), SYSCALL and SYSRET at CPL 0 and 3 and in V86 mode, 3DNow! at CPL 0 and 3. 39 lines, k6_2 706d7361, k6 e675bc5e on all emulated cores. Under KVM 8e06c25b and 49d5a337 on a Zen 4 host: the host CPU's MSRs 1Bh, 8Bh, 174h, C0000083h and C0000084h, CR4 bits, RDPMC, CMOV and SYSENTER are there too. opteron: f9b0b3a9, under KVM 4fa0fff2 (174h has 32 bits); with "enable apic=false" 87c830a3 and 781676b1. On a host without 3DNow! KVM finds a new #UD handler only when DOSBox-X gets control, so the program reads a port after it loaded its interrupt table | 386 |
| K8SYS | k8sys.asm (not generated) | cputype=opteron: CPUID 80000007h and 80000008h, every MSR there is in the ranges 0-4FFh, C00000xxh, C00100xxh and C00110xxh with its value and what can be written to it, the bits of EFER, FS.Base and GS.Base, RDPMC. 118 lines, 168e55ff on all emulated cores, under KVM a3a01b50 on a Zen 4 host (with "enable apic=false" 3163301b and ee7138d4; EFER.LMA can be written without an effect, 174h has 32 bits, C0010131h is there, RDPMC reads the counters of KVM) | 386; prints a message on other CPUs |
| I7SYS | i7sys.asm (not generated) | cputype=core_i7: the leaves of CPUID, every MSR there is in the ranges 0-7FFh, C00000xxh, C00001xxh and C00100xxh with its value and what can be written to it, the bits of EFER, FS.Base and GS.Base, and RDTSCP. 165 lines, 50fe167d on all emulated cores, under KVM cb65e4c9 (SYSCALL in CPUID also outside of 64-bit code, 174h to 176h have more bits, EFER.LMA can be written without an effect) | 386; prints a message on other CPUs |
| APIC | apic.asm (not generated) | the local APIC and the I/O APIC (cputype=opteron, or "enable apic=true" with ppro_slow and later, which run.sh sets): which bits of the registers there are, the APIC switched off in the spurious vector register, interprocessor interrupts to the CPU itself with all kinds of destinations, NMI, the order of waiting interrupts, nested handlers, task and processor priority, errors, the timer (one-shot, masked, periodic, all dividers compared with the PIT), the PIT and the RTC (level triggered, remote IRR) through the I/O APIC, the 8259 through LINT0, the APIC base MSR and CPUID. 45 lines, 0fdfbc52 on all cores and under KVM with opteron, pentium_4 and pentium_iii; under KVM on a busy host the line with the dividers can differ, since it compares two clocks. QEMU differs in what is not in all APICs: reserved bits, error codes, the APIC off and on again | 386; prints a message without an APIC |
| LONG | long.asm (not generated) | the 64-bit mode (long mode) of cputype=opteron: from real mode to 64-bit code in the upper half of the address space and back; all general registers and XMM0-XMM15 across port I/O, HLT, interrupts and 8-byte accesses to video memory; no lost timer interrupt while INT3 goes on; the 64-bit interrupt table with an IST stack; #UD, #BP, #DE, #SS, #GP and #PF with their error codes and CR2, NX, read-only pages, single step, a breakpoint; CR8, the 64-bit MSRs, FS, GS and SWAPGS; SYSCALL and SYSRET with 64-bit and 32-bit code, interrupts from ring 3, compatibility mode; R8-R15 and XMM0-XMM15 after a BIOS call in real mode. With cputype=core_i7 SYSENTER and SYSEXIT instead of SYSCALL in 32-bit code, which Intel's CPUs do not have: 38 lines, 9991bcaf on all cores. cputype=opteron: 37 lines, ee8440fb on all cores (under KVM on a Zen 4 host) and in QEMU with KVM. "LONG S" stays in 64-bit mode for 4 seconds: `savestate.py --com LONG.COM --cputype opteron kvm:normal normal:kvm normal:normal` saves and loads a state of it | cputype=opteron, 16 MB; no EMM386 |
| LONGI | gen_long.py, long_run.inc | the instructions of 64-bit code, and some of 32-bit code in compatibility mode, with random and edge values: for each of the 1904 a checksum of 48 runs over all registers, the defined flags, XMM0-XMM15, MXCSR, memory, stack, and the exception with its error code and RIP. The comments in longi.asm say which instruction a number is; `nasm -dONLY=n` makes a program that prints the registers after each run of instruction n instead. 1904 lines, f340bf64 on all emulated cores and under KVM on a Zen 4 host. 3DNow! is in LONG3D. Not in it, because they differ by design: SYSEXIT in long mode, the instructions a later host has and this CPU does not | cputype=opteron, 16 MB; no EMM386 |
| LONGS | gen_long.py, long_run.inc | sequences of 6 to 20 or so random instructions with conditional jumps, SETcc, CMOVcc, PUSHFQ, loops and SSE, with the harness of LONGI: what a dynamic core keeps in host registers and flags from one instruction to the next. `gen_long.py OUTDIR --seed n` makes other sequences. 900 lines, bb5a89f4 on all cores and under KVM on a Zen 4 host | cputype=opteron, 16 MB; no EMM386 |
| LONGC | gen_long.py, long_run.inc | the same as LONGS in 32-bit code of compatibility mode, with segment prefixes. 900 lines, 9e056c37 on all cores and under KVM on a Zen 4 host | cputype=opteron, 16 MB; no EMM386 |
| LONGX | gen_long.py, long_run.inc | the same as LONGS and LONGC for x87 instructions, a third of it in 32-bit code: random values, TOP and control words with all exceptions masked, and at the end the whole state from FNSAVE without the pointers to the last instruction and operand (`nasm -dPOINTERS` has them; under KVM on AMD they are not reliable). `gen_long.py OUTDIR --faults` has empty registers, full stacks and exceptions that are not masked as well, which DOSBox-X does not do in all details as the CPU does: only for comparing the cores. `nasm -dONLY=n -dSTATE` prints the x87 state after each run of sequence n. 700 lines, 34c754dd on all cores and under KVM on a Zen 4 host | cputype=opteron, 16 MB; no EMM386 |
| LONGU | gen_long.py, long_run.inc | the sequences of LONGX with overflow, underflow and precision exceptions that are not masked in some of the control words, and more numbers near the limits of the formats. 700 lines, c332c806 on all cores and under KVM on a Zen 4 host | cputype=opteron, 16 MB; no EMM386 |
| LONG4 | gen_long.py, long_run.inc | the same for what cputype=core_i7 has more than opteron: SSE3 to SSE4.2, CRC32, POPCNT, CMPXCHG16B, RDTSCP, LAHF, SAHF and FISTTP, 661 tests with one of them and 500 sequences, a quarter in 32-bit code. In the sequences the operands are aligned where they have to be: the dynamic core does not store the flags at a #GP if a later instruction sets them. 1161 lines, 14e24cfa on all cores and under KVM on a Zen 4 host, also the same with `--seed` 1 to 3 | cputype=core_i7, 16 MB; no EMM386 |
| LONG3D | gen_long.py, long_run.inc | the same for 3DNow! in 64-bit code and compatibility mode, which core=kvm hands to the 64-bit core on a host without it: every instruction with a register and with operands of all addressing forms, prefixes, invalid suffixes, UD2, faults, CR0.TS and CR0.EM, single step, the guest's breakpoints; also MMX and SSE operands above 4 GB. `gen_long.py OUTDIR --registers` loads the 3DNow! operands with MOVQ first, the output has to be the same. 145 lines, 645dc34f on all cores and under KVM on a Zen 4 host | cputype=opteron, 16 MB; no EMM386 |
| FPUSTATE | fpustate.asm (not generated) | the x87, MMX and SSE registers and MXCSR before and after DOS and BIOS calls, also with initial values. 10 lines, fa62903a on all cores. savestate.py saves a state of it on one core and loads it in another DOSBox-X on another core (12 pairs, 6 seconds) | SSE (pentium_iii) |
| RTC | rtc.asm (not generated) | the number of periodic RTC interrupts (IRQ 8) in 5 seconds of the BIOS timer at 1024, 512, 256, 64 and 8 Hz: "ok" or the count. 5 lines, all "ok" on all cores; takes 25 seconds, a busy host can lose some | 386, real mode |
| PMTIMER | pmtimer.asm (not generated) | the ACPI timer (needs acpi=1.0 or later and the PCI bus) for 20 seconds: its count must not go backwards, its status bit must not come before the top bit of the count changes, its rate. "0 steps back", "0 early of 8 status bits" (sometimes 9), "rate ok" | 386, real mode |
| TSCPIT | tscpit.asm (not generated) | the rate of the TSC against PIT channel 2 in the first 5 ms of polling it and over 0.9 s, for core=kvm with cycles=max (run it by hand): two numbers in MHz, less than a factor of 2 apart, and PASS |
| TSCVGA | tscvga.asm (not generated) | the rate of the TSC against PIT channel 2 while the program draws in a 16-colour mode, for which core=kvm goes to an emulated core (run it by hand, about 5 s): lowest, average and highest MHz of 120 rounds, "went back 0" and PASS |
| REPOUTS | repouts.asm (not generated) | REP OUTSB and OUTSW to the attribute controller and the CRTC, read back: segments, directions, 16-bit and 32-bit addresses, page boundaries, the end of the segment, (E)SI and (E)CX; then its speed on an unused port (run it by hand, about 4 s): "data ok" and a number near that of the other cores | 386 + VGA, real mode |

`triple/run.sh [dosbox-x]` is separate: triple faults and CPU resets from protected mode (no IDT,
stack page not present, reset from the #PF handler, INT on a bad stack), each with a return to
real mode through the CMOS shutdown byte and with a full reboot, on all four cores. It prints
`ok` or what came instead for each case.

`dmacode/run.sh [dosbox-x] [cores]` is separate too: a Sound Blaster DMA write (DSP command E2h)
changes an instruction that has already run, and the next call must run the new one.
ATIROM does the same with the paged ROM of an ATI VGA Wonder XL (a made-up ROM): it must print 0.

`kvmtlb/run.sh [dosbox-x]` is separate too: page table changes (INVLPG, CR3 reload) made while the
KVM core has the guest on the emulated core. It prints the number of reads that still showed the old
page, which must be 0000.

`stidelay/run.sh [dosbox-x] [cores]` is separate too: interrupts enabled by STI must wait until after
the next instruction. Many sequences of CLI, filler, STI and an instruction run with IRQ 0 at 20 kHz,
waiting or coming at any time, also at the end of a page; it prints PASS, or the number of interrupts
directly after STI, wrong flags, lost interrupts and IF still clear. On the KVM core
cycles=3000 cannot keep up with the interrupts (it prints "no output").

"Real mode" means plain DOS without EMM386 or another V86 monitor: these programs enter
protected mode themselves. Programs whose output has no line break print one checksum.

The benchmarks in `bench/` (BSB bit scan, JPB conditional jumps, ADB ADC/SBB, SBL, SHB shifts,
NDB NEG/INC/DEC, RPB REP MOVSD/STOSB/MOVSW) are loops for timing host user time; they print a
checksum at the end.

## Results under DOSBox-X (main-ai, 2026-12-17)

Same on all three cores unless noted. `n md5` = output lines and md5 prefix.

| Program | 486 | pentium |
|---|---|---|
| BTV | 641 c89dde15 | same |
| LZG | empty (no mismatches) | empty |
| ADS8 / ADS16 / ADS32 | 856537bb / 3ebe8c29 / 451ab084 | same |
| SHS8 / SHS16 / SHS32 | be0aed3f / 6fd6fd86 / bc30fab8 | same |
| IDN8 / IDN16 / IDN32 | 4049717c / fec632e4 / db14d426 | same |
| RMW | 420 9306f643 | same |
| PFW | 192 59536716 | same |
| STR | 852 3cc0c5e2 | same |
| SLM | 2160 f8e31065 | same |
| SLO | 1 24d47796 ("0586 0332 0000") | same |
| ROTNOP | 158 20bcdc4f | same |
| LJC1 / LJC2 / LJC3 | 48 d26c4526 / 48 22f2d90e / 48 4f304a25 | same |
| LJC4 / LJC5 / LJC6 | 48 63cc7faf / 48 d0bebd98 / 48 ab9e9a83 | same |
| LJC7 | 48 83ff9598 | same |
| SMD | 1 fb58c49d (normal and dynamic_rec; dynamic_x86 not run) | same |
| FPC | 2 2ec3e1a4 (normal and dynamic_rec; dynamic_x86 not run) | same |
| FPA | 6 ef0f21cc (normal and dynamic_rec; dynamic_x86 not run) | same |
| VGW | 1 f6ee8d80 (normal and dynamic_rec; dynamic_x86 not run) | same |
| MLF | 1 5b1c0f76 (normal and dynamic_rec; dynamic_x86 not run) | same |
| IOS | 252 1132187f | same |
| STF | 1434 b9e24754, also on KVM (the host's CPU) | same |
| UDF1 | 28: normal and dynamic_x86 0eba2539, dynamic_rec 93ba9aac | 28 d6a94f0b |
| UDF2 / UDF3 / UDF4 | 72 b896387d / 112 bc092785 / 96 c8f41744 | same |

PFW and ROTNOP look for a rotate or shift to memory whose count changes nothing: all cores now
write the operand back and take #PF on a read-only page, as the 486 below does (the normal core
skipped the write before). cputype=486 uses the Pentium's undefined flags (CPU_UndefFlagsP5 and
the other 486 gates), so it now gives the Pentium's results except for MUL/IMUL in UDF1, which
stay as before at 486 (and differ on dynamic_rec, which leaves SF/ZF/AF/PF unchanged there; the
other cores compute them from the result). IDL's B counts differ between the cores (speed).

## Results on a real 486 (Intel 486DX2, CPUID 0435, 2026-12-17)

A laptop on the serial port, plain DOS 7 with HIMEM.SYS, run through remsrv (doslib
tool/remctl/serial). CPUINFO: EFLAGS.AC and ID toggle, CPUID max leaf 1, "GenuineIntel",
signature 00000435, features 00000003 (FPU, VME), CR0 00000010.

* The same as DOSBox-X at cputype=486 on all cores: LZG, ADS8/16/32, SHS16/32, IDN8/16/32, STR,
  SLM, LJC1-7, IDL ("A ok"; the B calibration counts measure speed), and PFW and ROTNOP's #PF
  column (every rotate or shift to memory faults on a read-only page, also with CL=0, 32 and
  RCL/RCR by 9/17). PFW had 144 lines then, without BTS/BTR/BTC.
* Different only in undefined flags, at first: BTV (SETcc after IMUL), RMW (OF of RCL by 9),
  SHS8 (8-bit shifts by 16 and 24), ROTNOP (OF of RCL by 9/17), UDF1-4. These were the same as
  DOSBox-X's Pentium results except for MUL/IMUL, so cputype=486 now uses the Pentium rules
  there: RMW, SHS8, ROTNOP and UDF2-4 match the 486 exactly on all cores. Still different:
  MUL/IMUL's SF/ZF/AF/PF (UDF1, and BTV, which tests them after IMUL); see TODO.md.

The laptop's output of the programs that differ (and CPUINFO) is in `hw-486dx2/` (CR removed).

## The 64-bit tests with cputype=core_i7

LONGI 2a6d3943, LONGX a83b4c84, LONGU 51236623, LONGS bb5a89f4 and LONGC 9e056c37 on all emulated cores. LONGS and LONGC are
those of the Opteron. The others differ from it where Intel's CPUs do: FXSAVE always stores the pointers to the last x87
instruction and operand, FCOMI clears C1, and FPREM of a denormal number. Under KVM on an AMD host the results are those of
the host's CPU (LONGX 34c754dd and LONGU c332c806 as with the Opteron), and SYSCALL works in 32-bit code. On an Intel host
this was not run yet.

## core=kvm on an Intel host (Core i7-8565U, Linux 6.1, 2026-12-27)

All programs with cputype=pentium_mmx, k6_2 and opteron. X87IRQ, X87INT2, X87CMP and X87PTR are the same as on an AMD host.
The others that differ do so mostly in what the two makers' CPUs leave undefined (flags after shifts, BT and MUL, BADDESC,
UDF1 to UDF4, MMX, SYSENT, ...); these were not looked at one by one. In particular:

* X87POST is 762d4327 on all CPU types, as on a real Pentium MMX: the rounding of FSIN is Intel's.
* X87WAIT: the opcode that FNSTENV stores is 0.
* LONG does not end. It runs SYSCALL in 32-bit code, which Intel CPUs do not have in long mode. KVM emulates it but cuts
  the address of the handler to 32 bits (Linux 6.1; the code is the same in 6.18).

## x87 programs on a real Pentium MMX (2026-12-27)

Another laptop on the serial port, plain DOS 7 without EMM386. X87PTR, X87WAIT (39311664), X87IRQ, X87INT2 and X87CMP are
the same as in DOSBox-X at cputype=pentium_mmx. X87POST differs in the rounding of FSIN of a small number. X87LAST: x87
instructions without a memory operand set the operand pointer to DS:0 there (112 of 200 lines; in real mode the addresses
also depend on where DOS loads the program); DOSBox-X and AMD CPUs leave it alone. Seen with other programs:

* With CR0.NE clear FNSTSW, FNSTCW, FNSTENV, FNSAVE, FNCLEX and FNINIT take a pending IRQ 13 before they run (the return
  address is that of the instruction). A Zen 4 and DOSBox-X do not, so FNCLEX or FNINIT right after the exception avoids
  the interrupt there.
* The CPU asserts FERR#, and so IRQ 13, with CR0.NE set too. An INT 75h handler that runs an x87 instruction that waits
  before FNCLEX then gets #MF (INT 10h) for ever.
* The INT 75h handler of the BIOS is the one that DOSBox-X has: port F0h, EOI, INT 2.
