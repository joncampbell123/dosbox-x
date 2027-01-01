# DOSBox-X CPU emulation TODO

Remaining problems found by the CPU tests in doslib-ai `testing/cpu/ins`
(8086.EXE, 286.EXE, 286P.EXE, 386.EXE). The segment limit checks are in
`src/cpu/core_normal/seglimit.h` (normal and 286 cores, and the prefetch cores
since 2b2532069), `src/cpu/core_full.cpp`, `src/cpu/core_dyn_x86/decoder.h` and
`src/cpu/core_dynrec/decoder_basic.h`. The simple core skips limit checks by
design, to stay fast.

8086.EXE, 286.EXE and 286P.EXE pass on the normal, full and dynamic cores
since 1c57b9771 (type checks, accessed bits, B=0 expand-down, dynamic core
PUSH/POP #SS, full core MOV CS and string limits, 286 SMSW, 8086 SHR flags
and string word wrap). 386.EXE, including its "PF restart" group, passes on
the normal, full, dynamic_x86 and dynamic_rec cores since c869b10c6.

The prefetch core is selected with cputype=..._prefetch (core=normal), not
core=prefetch, which is not a core name and falls back to core=auto. Results
from runs with core=prefetch before 2026-12-14 were not the prefetch core.
Since 2b2532069 the prefetch core passes 8086.EXE (8086_prefetch), 286.EXE
and 286P.EXE (286_prefetch) and 386.EXE (386_prefetch, 486_prefetch).

## Prefetch core

- [x] Windows 3.1 (~/emu/win311 setup) does not reach the desktop with
  cputype=486_prefetch: the log fills with "INT10:PutPixel_VGA_w: 320!=280"
  about 21 s in. 386_prefetch and cputype=486 (normal core) boot fine.
  Happens before 2b2532069 too.
  Done in 6dafe2e86: the 32-byte queue read ahead into the next page
  (a prefetch page fault); with paging on, filling ahead now stops at the
  page end. Windows 95 on 486_prefetch (checked 2026-12-14): boots, and a
  15 minute Win32 paging stress test (add/adc, BTS, XADD, string copies,
  recursion) ran without errors at 4 MB (heavy swapping, 13 passes, same as
  the normal core) and 16 MB. Not compared with a build before 6dafe2e86.

## Segment protection

- Pushes done while an exception or interrupt is delivered, and during far
  CALL/RET/IRET in cpu.cpp, are not limit-checked. 286P.EXE's "Ring 3" group
  passes on the normal and full cores now (checked 2026-12-14; its "pop past
  SS limit" used to give #DF instead of #SS), so the remaining cases need a
  test of their own.
- The 286 core's string instructions still use the FFFFh "no check" limit
  value.
- The dynamic_rec core checks ModR/M operands, MOV moffs and PUSH/POP
  since 569d94473 (all the CPU tests pass there), but not FPU memory
  operands or PUSHA/POPA/ENTER/LEAVE, which go through their own C
  functions. FPU operands are not checked by the normal core either.
- [x] String instructions on the dynamic cores (found 2026-12-16 with the
  Sims setup under Windows 98 on core=dynamic: invalid page fault in
  _WUTL951.DLL, a NULL read; Win98's flat Win32 data selector is
  expand-down, see 71471a2df for the normal core).
  - dynamic_x86 did no limit check for any string instruction: dyn_string
    left decode.ea_check cleared. Fixed in eb03acfad; a fault keeps the
    (E)SI/(E)DI/(E)CX progress and restarts the instruction.
  - dynamic_rec checked SCAS/CMPS (they go to the normal core) but not
    MOVS/LODS/STOS. Fixed in 2b8aa8dd2: dynrec_string_slow sends an
    instruction whose accesses (all REP iterations) leave the limit, wrap a
    16-bit address or need other segment checks to the normal core.
  - Test: a32 string instructions in real mode with (E)SI/(E)DI past FFFFh,
    single and REP (17 cases), give the same #GP and registers as the normal
    core on both dynamic cores. INS/OUTS are not in it. Not yet confirmed
    that this fixes the Sims crash itself.

## Real 486 comparison (undefined flags)

The cputest programs (src/tools/cputest) ran on a real Intel 486DX2 laptop
(CPUID 0435, features FPU+VME) on 2026-12-17; its output is in
src/tools/cputest/hw-486dx2 and the summary in the README there. Everything
with defined results matches cputype=486 on all three cores. The rest:

- [x] A rotate or shift to memory whose count changes nothing (masked
  count 0, RCL/RCR by a multiple of 9 or 17) is a write on the 486 and
  faults on a read-only page (ROTNOP, PFW). The dynamic cores did that; the
  normal, simple and prefetch cores skipped the write until the
  CPU_SHIFTOP_WRITEBACK change in instructions.h (386+ cores only; the 8086
  and 286 cores were not checked and keep skipping it).
- [x] cputype=486 now uses the Pentium's rules where the 486DX2 matched
  DOSBox-X's Pentium model (UDF2-4, BT*, BSF/BSR, RMW, SHS8, ROTNOP all
  identical to the hardware now): CPU_UndefFlagsP5 in cpu.h, the 8-bit
  shift by 16/24 and RCL/RCR OF gates (CPU_ARCHTYPE_486NEW), and the 4GB
  wrap #GP (CPU_SegLimitWrapFaults; doslib-ai 386.EXE "Limit 4GB" fails on
  the 486DX2 otherwise). cputype=486_old (no CPUID) keeps the 386 rules;
  a 486 without CPUID was not checked.
- The 486DX2 writes segment registers in 32-bit interrupt frames (V86 exit,
  task-switch faults) with 16-bit stores: the upper word keeps the old stack
  contents (doslib-ai 386.EXE saw ES=22223866). DOSBox-X zero-extends, which
  the SDM allows; the test now compares 16 bits. Not emulated.
- CPUID: cputype=486 reports signature 0402 and FPU+PSE (PSE from the
  enable pse setting; no 486 has PSE). The laptop reports VME, which
  DOSBox-X only reports for Pentium and later.
- The undefined flags below depend only on the operands on the 486 (the
  UDF programs run each case from all flags clear and from all set and get
  the same result). All but MUL/IMUL turned out to match DOSBox-X's Pentium
  model and are emulated now (the [x] item above); the list is kept as the
  record of what the 486 does ("DOSBox-X" here means cputype=486 before
  that change):
  - MUL/IMUL (all forms, the one difference left): SF/ZF/AF/PF. ZF is
    set when AL/AX/EAX is 0 but not for 1 x 0, so they come from the
    multiplier's internal state. The
    cores also disagree with each other: dynamic_rec leaves SF/ZF/AF/PF
    unchanged, normal and dynamic_x86 compute them from the result.
  - BSF/BSR: OF/SF/AF/PF/CF get operand-dependent values (DOSBox-X clears
    them); ZF is right.
  - BT/BTS/BTR/BTC: OF varies with the operands (DOSBox-X clears it);
    SF/ZF/AF/PF are left as they were.
  - 8-bit SHL/SHR by 16 or 24: CF and OF as for a shift by 8 (for 81h:
    CF=OF=1), DOSBox-X gives 0. Not seen for 16/32-bit operands.
  - RCL by 9/18/27 (byte) or 17 (word): OF is set from CF xor the top bit,
    as the Pentium branch in RCLB/RCLW already does. RCR by a multiple of
    9/17 also sets OF on the 486. Some RCL/RCR counts above 1 give a
    different OF too.
  - SHLD/SHRD: AF is set; OF follows another rule than DOSBox-X's.
  - DAA/DAS: OF is computed (DOSBox-X leaves it). AAA/AAS: SF/ZF differ.
    AAD: AF (and in some cases OF/CF) come from the internal add.
  Next: narrower MUL/IMUL sweeps (UDF-style) to pin down the 486 rule; check
  a 386 and a 486 without CPUID.

## Full core (core=full)

Goal: make the full core compatible enough to run Windows 95.

- [x] Support every instruction the normal core supports, 2026-12-25: INVD, WBINVD,
  RDPMC, SYSENTER and SYSEXIT were the last ones (compared by opcode table).
  SYSENTER and SYSEXIT raised #UD instead of #GP on all cores. SYSENT of
  src/tools/cputest gives the same result as on the host's CPU (KVM).
- [x] CMPXCHG r/m8 and r/m16, 2026-12-25.
- [x] CMOVcc and CMPXCHG8B, 2026-12-24. CMOV of src/tools/cputest gives the same
  result as on the host's CPU (KVM).
- [x] Normal core (and the dynamic cores, which use it for these), 2026-12-24:
  CMOVcc did not read its memory operand when the condition was false, so a page
  fault or #GP was missing, and CMPXCHG8B had no segment limit check.
- [x] CMPXCHG8B did not write its operand when the values differ, 2026-12-25: the
  CPU does (checked with KVM), so a read-only page gives #PF and the page gets
  dirty. With equal values and an operand across two pages, a fault on the second
  page came after the first half was written, and the exchange was lost. Test:
  CX8PAGE.
- [x] Instructions that read and then write their operand (ADD, XCHG, INC, ...)
  raised #PF for a not present page with error code 0 or 4 (reading), the CPU
  gives 2 or 6 (writing), 2026-12-25. CPU_Exception() looks at the instruction.
  Test: PFERR.
- [x] Found with PFERR, 2026-12-25: SHLD and SHRD with count 0 did not access
  their operand on the normal core, the CPU reads and writes it. SHL and the like
  by an immediate 0 did not write it on the dynamic cores, and by an immediate 32
  lost the flags on dynamic_x86. ARPL wrote its operand even if it did not change
  it, and with a 32-bit operand size cleared the 16 bits above it. ARPL in 32-bit
  code was #UD on core=full.
- [x] RDMSR/WRMSR, 2026-12-24.
- [x] MMX, SSE, SSE2 and FXSAVE/FXRSTOR, 2026-12-24: the full core includes
  core_normal/prefix_0f_mmx.h. MMX of src/tools/cputest gives the same result as
  on the normal core. Windows 98 boots, runs programs and shuts down with
  cputype=pentium, pentium_mmx, ppro_slow, pentium_ii and pentium_iii.
- [x] BTV of src/tools/cputest did not end: a bit offset in a register left the
  64 KB of the segment with 16-bit addressing, 2026-12-24.
- [x] src/tools/cputest: PFW, SLO and ROTNOP gave other checksums than on the
  normal core, 2026-12-24: no write for shifts with count 0, no segment limit
  check of FPU operands. All programs of run.sh give the same result now
  (IDL depends on timing).
- Windows 98 powered off with the "not shut down cleanly" flag of its FAT still
  set in 3 of 13 runs on core=full (0 of 2 on the normal core), not looked into.
  Not only the full core: also 3 of 10 runs on dynamic_x86 with the computer busy
  (cputype=pentium_iii). One of 25 runs there hung while shutting down.
- [x] Handle guest page faults: a page fault during an instruction must raise
  #PF in the guest and restart the instruction, as the normal core does.
  Done in c869b10c6: on a page fault the full core restores EFLAGS with the
  pending lazy flags, ESP and EIP. The same commit fixes the normal core
  (ADC/SBB/INC/DEC, XADD) and the dynamic cores (ADC/SBB, RCL/RCR to memory).
  Checked with the "PF restart" group of doslib 386.EXE (2c3702cba) and
  Windows 95 at 4 MB RAM, which did not reach the desktop on core=full before.

## MMX and SSE (core_normal/prefix_0f_mmx.h, all cores)

Found with MMX of src/tools/cputest, normal core compared with KVM (the host's
CPU), 2026-12-24:

- [x] SSE2 double precision instructions did not set the exception flags of MXCSR,
  2026-12-24. They also ignored its rounding mode and FTZ and never raised #XM.
  The software arithmetic of sse_fp.cpp does double as well now, checked against
  the host's CPU (360 million random operations).
- [x] The SSE2 integer instructions (66h and an MMX opcode) did not check CR0.TS
  and CR0.EM, 2026-12-24: no #NM, so an OS that switches the FPU state lazily
  could mix up the XMM registers of two programs.
- [x] 2026-12-25: 67h after 66h, F2h or F3h made the normal core forget the mandatory prefix; 66 0F AE /0 ran as
  FXSAVE; PUNPCKLBW/WD/DQ of MMX read 8 bytes instead of 4, PINSRW 4 instead of 2; eight SSE2 integer
  instructions did not check the alignment; invalid forms gave #NM instead of #UD with CR0.TS.
- [x] CMPPD and CMPSD with an immediate above 7 were #UD, 2026-12-24: the CPU
  ignores bits 3-7.
- [x] dynamic_x86 on the host FPU ignored the pointers to the last x87 instruction
  (FOP, FIP, FCS, FDP, FDS), 2026-12-24: FNINIT did not clear them, FNSTENV did
  not write them, FLDENV and FRSTOR did not load them, and FNSAVE stored those of
  the host FPU. Test: X87PTR.

## CPU types to add or complete

Planned (user, 2026-12-25). For each one: `cputype=` value, menu entry, CPUID (or none),
reset signature, default cycles, all cores or a fallback to one that can run it, test programs in
src/tools/cputest.

- [x] Pentium 4 (cputype=pentium_4, 0F24h), 2026-12-25. All SSE2 instructions were there; the system side is new:
  PAE (paging.cpp; 36-bit addresses), global pages, MTRRs, PAT, machine check and the other MSRs (kept, without an
  effect), checks of CR0, CR3 and CR4, CR4.TSD and CR4.DE with I/O breakpoints, CPUID with its extended leaves.
  P4SYS and MMX of src/tools/cputest agree with KVM except for the differences listed in the README there. With /PAE,
  Windows XP reaches the desktop on kvm, normal and both dynamic cores, Windows 2000 on these and full; without PAE,
  Windows 7 on kvm and Windows 98 on kvm and dynamic_x86. Not done:
  - HT and more than one CPU. The local APIC and the I/O APIC are there with "enable apic=true" (apic.cpp).
  - Debug store, last branch records, performance counters that count, thermal monitor, clock modulation.
  - PGE, MTRRs and machine check for cputype=ppro_slow, pentium_ii and pentium_iii, whose real CPUs have them too.
  - SSE and SSE2 are slow on the dynamic cores, see "are not translated" below.
- [x] PAE completed, 2026-12-26: also on cputype=ppro_slow, pentium_ii and pentium_iii, option "enable pae", PDPTEs
  loaded and checked when Intel CPUs do it, memory above 4 GB on kvm and the dynamic cores. "enable sse2" is on by
  default. Test: PAE of src/tools/cputest. A Linux 6.18 PAE kernel with processes that fork, copy on write and map
  memory runs on all cores, with up to 8000 MB on kvm; Windows 2000 with /PAE reaches the desktop on kvm
  (pentium_iii, pentium_4) and dynamic_x86 (pentium_ii). Not done:
  - With core=kvm "enable pae=false" only removes PAE from CPUID: KVM still accepts CR4.PAE.
  - Save states with more than 1 GB of memory and with memory above 4 GB: done, 2026-12-26. Before, SaveState
    refused more than 1 GB. Tested with a program that fills and checks all memory (8000 MB on kvm, 6000 MB on
    dynamic_rec, 3900 MB on dynamic_x86, 1500 MB on normal and full) and with Windows 8 Setup at 2048 MB on kvm.
    Saving takes about 1 s per GB on 8 threads (`zip_ostreambuf`, 2026-12-26), loading about 2 s per GB on one
    thread.
  - LOADSTATE of the debugger hangs if files are flagged with FLAGSAVE: closing a file runs INT 21h in the guest, which
    does not run while the debugger has stopped it. Not tested from the menu, where the guest is not stopped.
  - EMMS with a 66h, F2h or F3h prefix runs as EMMS; the host CPU raises #UD.
- [x] NX (No eXecute) bit with PAE and the option "enable nx" (user, 2026-12-26), done the same day. EFER.NXE
  (MSR C0000080h), CPUID 80000001h EDX bit 20, bit 4 of the page fault error code. A page with NX has
  `NoExecutePageHandler` as its read handler in the TLB, so the dynamic cores never find code in it; the
  interpreters call `PAGING_FetchNX()` where they do not know the page yet. Off by default, because the real CPUs of
  these types do not have it. Test: NX of src/tools/cputest, the same as the host CPU under KVM. Windows 8 Setup
  starts (error 5Dh without NX). A Linux 6.18 PAE kernel protects itself with it on all cores; its user programs only
  with a fix, `vm_get_page_prot()` keeps the 64-bit value in an `unsigned long` and loses the bit.
- [x] NEC V20, 2026-12-25: cputype=v20 (src/cpu/core_v20.cpp, its own interpreter), with the 80186 and NEC
  instructions and the 8080 mode. 3125000 instructions recorded from a real V20 (SingleStepTests/v20) give
  the same registers, memory and defined flags; the 8080 mode passes 8080EXM and the other usual 8080 tests.
  MSD reports "NECV20 or NECV30". See src/tools/v20test. Not done:
  - The flags that the manual leaves undefined, the time of the instructions and the prefetch queue (the
    test suite has the bus cycles of each instruction).
  - Whether the 8080 mode of a real V20 differs from an 8080: undocumented opcodes, ED with other bytes,
    AC after subtractions. No recorded tests yet (planned as v1_emulation of the suite).
  - A program for CP/M-80 software that uses the 8080 mode.
- [x] cputype=8086 and cputype=286 compared with SingleStepTests, 2026-12-25 (8086 v2, 80286 v1_real_mode; undefined flags
  not compared). A temporary hook in a copy of DOSBox-X set registers and memory and ran one instruction in the core.
  8086: 1356116 tests, 28600 were wrong, now 153. 286: 1478000 tests, 36004 were wrong, now 2401. The prefetch cores give
  the same totals. Left:
  - 8086: an instruction that runs over the end of its code segment (IP FFFFh to 0) is fetched from the next 64 KB.
  - 286: MOVSW, CMPSW, LODSW, STOSW, SCASW, INSW and OUTSW with a word at FFFFh: SI, DI and CX in the exception handler are
    those of before the instruction, a real 286 has changed them already (about 2080 of the 2401).
  - 286: no INT 13 for an instruction longer than 10 bytes; a shift by a masked count of 0 and an ESC without an FPU do
    not check a word at FFFFh; a few cases of ENTER; the division bug of the 286 (4 tests of F6.7).
  - Not compared: timing, bus cycles, the trap and interrupt sets, 286 protected mode, a real 80186.
- [x] cputype=v30, 2026-12-25: the core of the V20 under its own name. NEC's manual covers both with one instruction
  set, and no test suite recorded from a V30 was found. In PC-98 mode both report a V30 in 0000:0501h bit 6 and port
  42h bit 1. What a real V30 has and DOSBox-X does not:
  - A prefetch queue of 6 bytes (V20: 4), which programs can find with self-modifying code. As with the 8086, that
    would be cputype=v20_prefetch and v30_prefetch; the queue of core_prefetch.cpp works in units of 4 bytes, so
    core_v20.cpp needs one of its own.
  - The 16-bit bus: a word at an even address takes one bus cycle.
  - PC-98 machines with an 80286 or 386 and a V30 switch between them with port F0h bit 0.
- [ ] Boot PC-88 games with cputype=v20 and a PC-98 machine type (user, 2026-12-25). Works; games that need BASIC want a ROM file.
  - The 8080 mode of the V20 is not enough: games use Z80 instructions. So BOOT starts a PC-8801 of its own
    (core_z80.cpp, pc88.cpp, connected by pc88_dosbox.cpp), and the x86 CPU stands still.
  - Tested with the first disk of 969 game archives in src/tools/pc88test, V2 mode, 45 seconds, no key pressed: 870 show
    something of their own, 38 only the BASIC screen, 60 nothing, one has no image. Of these 98, most are still
    loading, are not the first disk of the game, or need V1 or N mode or a key. Not explained: about ten that are
    blank in all modes (Chikyuu Boueigun, 1986, jumps into data), Godzilla and Holy Grail (back to BASIC).
  - [x] Replacements for the ROMs, so that no file is needed (2026-12-26). See src/tools/pc88rom/README.md: about 450
    of 968 disks go the same way as with the real ROMs, 482 end with the message that they need BASIC.
  - [ ] N88-BASIC for them: an interpreter for the Z80 side. The boot sector of these disks loads DISK BASIC code
    that patches the ROM's hooks (ECBBh-EE0Dh) and calls into the interpreter (4FA9h first), so the addresses of the
    real ROM matter, not only the language. Survey first what the disks call. N-BASIC (N mode) is wanted by about 12.
  - [ ] Smaller things missing in the ROMs: calls into the extension ROMs through 3AB4h (sound BIOS, 16 disks), 392Dh.
  - [ ] Sound board II (YM2608 at ports 44h-47h, or A8h-ADh): its rhythm sounds need the samples.
  - [ ] Not there: wait states and the 8 MHz mode of the later models, 2HD disks (PC-8801MH/MA), the debugger
    shows the x86 CPU, FORMAT only clears the sectors that the image has.
- [x] AMD K6 and K6-2 cputypes (k6, k6_2), the K6-2 with 3DNow! (2026-12-25). See 3DNOW and K6SYS in
  src/tools/cputest. Windows 95, 98 and ME start with k6_2 on KVM, Windows 98 on both dynamic cores, XP Setup on
  KVM and dynamic_x86; a Win32 3DNow! program gets the right results. Windows 2000 with k6 on KVM was still
  starting after 95 s, about as far as with pentium_mmx. Not done or not known:
  - The tables of PFRCP and PFRSQRT are not documented. DOSBox-X's estimates are the correctly rounded values (14
    and 15 bits); the results after the Newton steps match AMD's documented accuracy.
  - The undefined flags of a real K6 (after shifts, multiplications...): as for the other non-Pentium types.
  - dynamic_rec leaves 3DNow! (and MMX) to the normal core.
  - KVM: see KVM-TODO.md.
  - Changing cputype while DOSBox-X runs ends core=kvm (the kernel does not take another CPUID after the vCPU
    ran). True for all types; the vCPU would have to be created again.
- [x] AMD Opteron emulation, including 64-bit long mode: six stages, done 2026-12-27. Open: a KVM bug on Intel hosts, below.
  - [x] Stage 1: cputype=opteron without long mode, on all cores (CPUID does not report it, EFER.LME is #GP).
  - [x] Stage 2: long mode with core=kvm (cpu_long in cpu_state.h). The state counts in cpu_long while EFER.LMA is
    set, the 32-bit registers are its low halves, for reading only. Interrupts from the PIC go into the vCPU with
    KVM_INTERRUPT (CPU_QueuedIRQ until KVM takes it), so the CPU itself uses the 64-bit IDT, the TSS and the IST.
    Linear accesses of DOSBox-X below 4 GB go through the 4-level tables (PAGING_LoadPDPTEs), PAGING_LongTranslate
    does any address. Checked with LONG.COM and Linux 6.18 (64-bit, with 32-bit programs) against QEMU.
    Left for later stages: Planar VGA
    stays on KVM in long mode.
    64-bit Windows Vista came later, see stage 5.
  - [x] Stage 3: an interpreter for 64-bit code, src/cpu/core_long.cpp and core_long/. It is the decoder while EFER.LMA
    is set with every core but kvm (CPU_LongCheckCore; the core of the settings comes back after that), and core=kvm uses
    it for single instructions (video memory with x87, SSE and so on) and when KVM fails. Compatibility mode runs in it
    as well, not in the 32-bit cores as planned: these have 32-bit descriptor table and TSS addresses. It has a TLB of
    its own (1024 entries per kind of access), 32-bit paging structures are not used. HLT is a flag in cpu_long.active.
    Checked with LONGI.COM (1904 instructions) and LONG.COM against KVM, Linux 6.18 on all cores, save states of Linux
    from and to KVM. Speed: about half of what the normal core has for the same loop in 32-bit code. Most of it is the
    chain RIP -> TLB -> fetch pointer -> length of the instruction, no single hot spot is left.
    Not there: SYSENTER frames for Intel CPUs, PCIDs, 1 GB pages, CMPXCHG16B, LAHF/SAHF in 64-bit code (the first
    Opteron does not have them; under KVM a later host does).
  - [x] Stage 4: the debugger, src/debug/debug_long.h: everything that is different while EFER.LMA is set is in LongMode()
    parts, addresses are 64-bit in all of debug.cpp. Stepping, breakpoints and logs run in the 64-bit interpreter on all
    cores, with core=kvm also (the vCPU's own single step ran over INT n and exceptions instead of into them).
    Checked on normal, dynamic_x86 and kvm, with and without heavy debugging, and in 64-bit Linux.
    Not there: debugger variables (IV) above 4 GB, a call stack or symbols, CPUSTATE shows the low halves.
    KVM only sets bits in interrupt_bitmap of the synchronized registers (kvm_run->s.regs), and never clears them:
    registers written back delivered an old interrupt again. KVM_ClearIRQBitmap() is needed at every read of them.
  - [x] Stage 5: local APIC and I/O APIC, src/hardware/apic.cpp, "enable apic" (auto: only opteron). DOSBox-X emulates
    them under KVM too (no in-kernel irqchip). The BIOS leaves virtual wire mode, so the 8259 pair works as before
    until the guest masks LINT0. Test: src/tools/cputest APIC. Checked with 64-bit Linux (I/O APIC, noapic, nolapic,
    without ACPI, SATA, save states between kvm and normal) and with the text and first graphical part of the Setup of
    Windows XP SP3 and Windows 8, 32-bit. 64-bit Windows Vista SP1 with core=kvm: installed in 30 minutes, shutdown,
    start from the hard disk, 32-bit programs (acpi=2.0c, "pci bus master=piix4" in [ide, primary], otherwise Vista has
    no driver for the CD-ROM drive). On the normal core only to the start of Setup. Without the APIC its loader stops with
    0xc0000225. Its clock counts the RTC interrupts, and falls behind when the host is too busy.
    Devices in 64-bit Vista (2026-12-26), all with its own drivers: HD Audio (playing and recording, 64-bit and 32-bit
    programs), USB on OHCI, EHCI and UHCI (disk, CD-ROM, tablet), SATA (disk, CD-ROM), and the RTL8139 network card. It
    has none for AC'97, the RTL8029AS and the Voodoo. Not tested: xHCI (it has no driver), the Sound Blaster cards.
    Not there: other CPUs, x2APIC, SMI messages, NMI through LINT1, the MP table (without ACPI Linux stays in
    virtual wire mode).
    Under KVM each write that lowers CR8 exits (KVM_EXIT_SET_TPR), and each EOI is an MMIO exit. If that is too slow for
    64-bit Windows: KVM_CAP_SPLIT_IRQCHIP has the local APIC in the kernel, with the I/O APIC in DOSBox-X.
    KVM delivers one event at a time: an interrupt (KVM_INTERRUPT) on top of an exception that DOSBox-X gives back
    (KVM_SET_VCPU_EVENTS) is forgotten without an error, and so is one on top of another interrupt. In the APIC it then
    stays in service for ever and blocks its priority and the lower ones. Linux did this in about 1 of 30 starts on a
    busy host, when it patched its code with INT3 ("Marking TSC unstable"). Test: src/tools/cputest LONG.
  - [x] Does cputype=opteron include 3DNow! and "extended" 3DNow! (user, 2026-12-26)? Yes: the 21 instructions of the
    K6-2, FEMMS and PREFETCH(W), and the five that came with the Athlon (PF2IW, PI2FW, PFNACC, PFPNACC, PSWAPD). CPUID
    80000001h reports both (EDX bits 31 and 30) and the MMX extensions (bit 22). Test: 3DNOW of src/tools/cputest with
    cputype=opteron, the same on the four emulated cores. With core=kvm on a host without 3DNow! DOSBox-X emulates them
    too.
  - [x] 3DNow! in long mode with core=kvm on a host without it (2026-12-26): as in 32-bit guests, by a breakpoint on the
    guest's #UD handler, see KVM-TODO.md. Test: LONG3D of src/tools/cputest, and a program on 64-bit Linux (Ubuntu's kernel
    6.14, 64-bit and 32-bit, with SIGILL and a debugger's hardware breakpoints).
  - [x] Stage 6: a dynamic core for 64-bit code on x86-64 hosts (2026-12-27), src/cpu/core_long/dyn.h, dyn_emit.h and
    dyn_translate.h. It runs in place of the interpreter with core=dynamic_x86 and dynamic_rec, and calls it for single
    instructions that it does not translate. Eleven guest registers are always in host registers, the flags are kept
    only if something reads them, blocks (one page, up to 48 instructions) jump to each other directly within a page and
    through a table otherwise. SSE and SSE2 are native unless an SSE exception is unmasked. Pages with translated code
    have the handler DynPage; a page whose code changes more than 64 times in a second is interpreted.
    Speed, interpreter / translator / KVM in seconds: start of 64-bit Linux 25.4 / 3.0 / 0.6, sorting 1.45 / 0.07 /
    0.03, floating point 2.72 / 0.05 / 0.02, system calls 0.83 / 0.18 / 0.01, fork 1.10 / 0.15 / 0.01.
    Checked: LONG, LONGI, LONG3D, LONGS (new: random sequences), K8SYS and APIC equal to the interpreter and KVM; 64-bit
    Linux with checksums of sorting, SSE2, string functions, self-modifying code, signals, fork, exec, threads, 32-bit
    programs, 5 GB of memory; a cache of 300 KB that is full all the time; hosts where memory cannot be writable and
    executable; save states between all cores in the middle of it; breakpoints and single steps.
    32-bit code of compatibility mode is translated too if CS, DS, ES and SS are flat (2026-12-27); FS and GS can have a
    base and a limit; writes with a CS prefix go to the interpreter for the #GP. Test: LONGC (random sequences in
    32-bit code). 32-bit programs in 64-bit Linux, interpreter /
    translator / KVM in seconds: sorting 2.03 / 0.12 / 0.04, hash 3.11 / 0.22 / 0.16, string functions 10.98 / 1.41 / 0.08,
    the "long" test (long double and 64-bit integers) 0.78 / 0.11 / 0.01, x87 floating point 3.41 / 0.12 / 0.02.
    x87 instructions are native too (2026-12-27) while the guest masks all exceptions: guest registers stay in the host's
    x87 within a block, TOP is known when a block is translated and checked once in it, stack faults go to the
    interpreter. FPTAN, FSINCOS, FXTRACT, FDECSTP, FINCSTP, FBLD, FBSTP and FNSTENV are interpreted. Popped registers are
    not written to memory, so the contents of empty registers differ from the interpreter. Test: LONGX, which also
    showed several differences between fpu.cpp and the CPU, now fixed. Unmasked overflow, underflow and precision
    exceptions store the result and pop as on the CPU too (2026-12-27; tests LONGU and X87POST). #MF with CR0.NE
    comes at the next x87 or MMX instruction that waits on all cores (2026-12-27; test X87WAIT). With CR0.NE
    clear (DOS, Windows 98) the CPU stops at such an instruction until IRQ 13 comes (2026-12-27; test X87IRQ, and a Win32
    program on Windows 98, whose VMCPD counts on that: it sets CR0.TS in its IRQ 13 handler and raises the exception at
    the #NM of the instruction). On core=kvm the vCPU just stays at the instruction, so KVM_X87Stopped() looks for that at
    the end of a time slice, and the normal core runs the guest until the exception is dealt with. Not tested: an Intel
    host, where KVM keeps CR0.NE set for the CPU and the guest would get #MF (INT 10h) instead of IRQ 13. The BIOS
    handler of INT 75h calls INT 2 as on a PC/AT (2026-12-27; test X87INT2). Compared with a real Pentium MMX on 2026-12-27
    (src/tools/cputest/README.md; FCOM, FLDCW, FLDENV and FPREM fixed after that). Different there and not emulated: the
    instructions that do not wait take a pending IRQ 13 first, FERR# also with CR0.NE set, x87 instructions without
    an operand set the operand pointer to DS:0, and the rounding of FSIN. Hosts without the x86 FPU code do not
    change the exponent of the result.
    Not done: 16-bit code, 16-bit addresses (67h) and other segments in compatibility mode are interpreted; MMX,
    3DNow!, RCL and RCR, PUSHA and POPA, string instructions and most system instructions are run by the interpreter one
    at a time. When an instruction faults, the arithmetic flags in the frame can be old ones if a later instruction in
    the block sets them anyway. Not tested: a Windows or macOS host.
  - [x] Test IRQ 13 for x87 exceptions with core=kvm on an Intel host (2026-12-27, Core i7-8565U, Linux 6.1). It did not
    work: VMX keeps CR0.NE set for the CPU, so the guest got INT 10h instead of IRQ 13, and VM entry was refused after
    some callbacks. Both fixed. X87IRQ, X87INT2 and X87CMP give the same as on an AMD host, and Windows 98 gives a Win32
    program its 10000 exceptions (5 of 5 runs). See "Findings to keep in mind" in KVM-TODO.md.
  - [ ] core=kvm on an Intel host with cputype=opteron: SYSCALL in 32-bit code of a 64-bit system (32-bit programs on
    64-bit Linux use it on AMD CPUs) goes to an address cut to 32 bits. This is a bug of KVM: x86_emulate_insn() in
    arch/x86/kvm/emulate.c still has the 32-bit mode after em_syscall() (seen in Linux 6.1, the same code in 6.18).
    Perhaps DOSBox-X can catch it with a breakpoint at the cut address. LONG.COM shows it: it does not end.
  - [x] Linux with ACPI after loading a save state (core=kvm): the hang of 40 s or more with console=ttyS0 is gone since
    the serial ports are in the state (2026-12-27, 11 states from all parts of a boot and test run). The TSC jumped by 0.6
    to 1.8 s, the time of saving and loading: fixed, KVM_HoldTSC(), `tscjump.py`. Linux still marks the TSC unstable now
    and then, already while it boots: with cycles=max the emulated time falls behind the host's (80 to 120 ms in half a
    second) while the guest makes many exits, until the cycles are adjusted. It uses the ACPI timer then.
  - VM_CR (C0010114h) has to exist although AMD documents it with SVM, which this CPU does not have: Windows 8
    reads it on every AMD CPU so early that a #GP ends in a double fault (bug check 7F, 8).
  - KVM on a host without 3DNow!: a guest that loads a new interrupt table and runs 3DNow! instructions before
    DOSBox-X gets control (at most 1 ms) gets #UD.
  - Long mode: 64-bit registers and R8-R15, XMM8-XMM15, REX prefixes, RIP-relative addressing, 4-level
    paging with NX, 64-bit IDT and TSS (IST), compatibility mode, SYSCALL/SYSRET with SWAPGS, EFER,
    more than 4 GB of memory. Needs PAE first.
  - References: ~/decomp/decomp-doc/x86 (AMD64 differences, paging, system registers, MSRs).

## Weitek coprocessor (user, 2026-12-27)

- [x] Emulation of the Weitek 3167 "Abacus" (cputype=386) and 4167 (486): src/cpu/weitek.cpp, option "weitek" in [dosbox].
  Weitek's 67TEST and 67DIAG (WeitekDisk.zip on geekdot.com) accept both chips on all cores and core=kvm, their Mandelbrot
  and shading demos draw the same pictures as with the x87. Test program: WEITEK in src/tools/cputest. The notes about the
  hardware:
  - How it works: the address of a memory access is the instruction, the data are an operand. As Open Watcom's
    disassembler decodes it (~/src/open-watcom-v2/bld/wdisasm: c/wcode.c, h/wcode.h): offset bits 10-14 operation, bit 15
    double precision, bits 2-6 destination register, bits 7-9 with bits 0-1 source register; register 0 is the data bus.
    Operations: load, store, add, subtract, multiply, divide, negate, absolute value, square root, multiply and
    accumulate, compare, test, conversions, load and store of the context register.
  - Weitek's data sheet of the 4167 (July 1989, DOC 8943, a scan of 32 pages) is in ~/doc/weitek (user, 2026-12-27). It
    confirms the bit layout (page 25, with ADD.S = 0) and lists all instructions (pages 21 to 23). It says that software for the 1167 and
    3167 runs on it; SUB, SQRT and MACD are not on the 1167.
  - Weitek's data sheet of the 3167 (September 1988, 64 pages, with text) has the rest:
    https://www.bitsavers.org/components/weitek/dataSheets/WTL-3167_80386_Floating-Point_Coprocessor_Sep88.pdf
    Printed page 21 to 23 registers and context register, 32 and 33 all operation numbers and operands, 34 and 35 accesses,
    42 to 48 rounding, exceptions and tables of the results for zero, denormal, infinity and NaN.
    The operation numbers are those of Open Watcom.
  - Registers: ws0 to ws31 single precision, ws0 with restrictions; pairs are the doubles wd0, wd2 to wd30, the upper half
    in the even register. MAC adds to ws2, MACD to wd2. A double from the CPU: the lower half is loaded into ws1 first, then
    the upper half is the operand.
  - Numbers (pages 26 to 28): always "fast mode", denormal operands and results are zero. Invalid operations give a NaN with
    all bits set and sign 0. Four rounding modes. Exceptions: undefined opcode (also a read that is not a store), precision,
    overflow, underflow, zero divide, invalid. An unmasked one raises an interrupt some time later, IRQ 13 on
    AT-compatible systems (page 6).
  - Context register: bits 28-31 MDSEL (0000 loads all fields, 1100 all but the mode; other values set up the chip), 26-27
    rounding (0 nearest, 1 zero, 2 up, 3 down), 25 conversions to integer always toward zero, 24 fast mode (always 1), 16-23
    exception masks (1 = masked), 8-15 condition codes, 0-7 exceptions so far. Exceptions from bit 7 down: data chain
    (never set by the 3167), undefined opcode, precision, underflow, overflow, zero divide, enabled exception (the level of
    the interrupt line), invalid. The compares set Z (bit 14), C2 (10) and C0 (8) as FCOM would: equal 100, less 001,
    greater 000, unordered 111.
  - Power-up sequence of programs: B8000000h, then WFSTRL reads the revision level (bits 8 to 15 are 0 for the first 1167);
    16000000h or 56000000h and 98000000h; 64000000h, A0000000h, 30000000h; 03FF0000h (4167, pages 18 and 19).
  - Accesses: an instruction with two registers works with any access, usually a byte (MOV [addr],AL), whose address has the
    source in bits 0-1. A misaligned dword is two accesses and so two instructions. REP MOVSD and REP STOSD go through
    the destination registers, also with arithmetic instructions.
  - Found out with Weitek's programs, 67MACROS.EQU and the description of 86Box pull request 9035: WFSTRL is the store of the
    context register with register 31, masked with FF00h (0200h: 4167 revision H1A, 0: 3167); WFMULN is (-a) * b, so a
    zero gets the other sign, but WFNEG is 0 - a; FIX of a number that is too large sets the overflow and precision
    flags; operation 3Fh is undefined only on the 4167; the macros load and store doubles with two single accesses.
  - Detection: INT 11h EAX bit 24 (present) and bit 23 (page tables of the EMS manager are right for it), perhaps
    port E4h bit 0 (~/decomp/decomp-doc/x86/interrupts/int11h.md). With paging or in virtual 8086 mode the
    program or the memory manager has to map C0000000h.
- [ ] Weitek, what is left:
  - The WTL 1167 (no SUB, SQRT and MACD, another revision). No program is known that needs it.
  - Timing: an instruction takes no more time than another memory access. The interrupt comes at once,
    the real one some time later.
  - Not known: what a word or a byte as an operand from the bus does (the other bits are zero here), and the undefined
    condition code bits. No results from a real chip except those in Weitek's programs.
  - Speed: all cores go through the page handler, about 60 to 90 ns for each access on a Zen 4. With core=kvm each
    access leaves the guest and takes more than 2.5 microseconds. The dynamic cores could call the emulation directly.
  - Try real programs that use the chip.

## Dynamic x86 core (core=dynamic_x86) speed

Profiling: DOSBOX_X_PERF=jitdump and scripts/perf-dyn-x86.sh (6e58bdbf6).
dynamic_rec blocks are named too since fe0fecede ("dynrec CS:EIP/32").

dynamic_rec x64 code generation, from the Quake profile (2026-12-17):
- Done in 0d4ab616e: code cache allocated 1 GB below the static data, so guest
  state accesses are RIP-relative (were push/movabs/op/pop). Quake 13.5 -> 10.9 s.
- Done in 178f770c9: helper calls are "call rel32" + 7 byte nop (12 bytes, the size the
  flags optimization rewrites), TLB/dispatch table addresses via lea [rip]. Quake
  about 1.5%.
- 32-bit Linux build (i386): since 2026-12-27 all cputest programs give the results of the 64-bit build, except IDL (the
  first tick is one PIT count shorter, x87 instead of SSE rounding in the timer code). The 32-bit x86 backend of
  dynamic_rec has DRC_PAGING_SAFE now; its helpers are cdecl or fastcall, so the wrapper that catches the page fault is a
  template with the type of the helper. Windows 98 checked (14 starts, x87 exceptions). Not compiled: 32-bit Windows
  (the wrappers alone were tried with mingw32 under Wine) and Visual C++.
- Found with a 32-bit build (615a99c66): helpers declared DRC_FC must be called with
  the fastcall forms (gen_call_function_raw, _R3, _m, _mm); _I/_R/_II etc. push
  the parameters on 32-bit x86.
- Run code and link stubs are 6-8% of Quake, but about 3/4 of that is the host FPU
  save/restore stubs (fnsave/frstor, 62 ns per pair, the cheapest full save here;
  FXSAVE+FNINIT+FXRSTOR 75 ns, XSAVE 120 ns) around port I/O: Quake does about
  900k PIT accesses per emulated second (OUT 43h latch, 2x IN 40h). Kept as is
  (user, 2026-12-17): the PIT/PIC code uses long double (pic_tickindex_t) and may
  use floating point in the future, so port handlers keep running with the
  guest x87 state saved. The block dispatch lookup is the other ~1.5%.
- Done in 50f317f1c: the lazy flag getters had a stack protector frame because of the
  LOG object in their default case (about 30% of get_CF's samples); messages moved
  out of line.
- Doom timedemo on dynrec (2026-12-17): 8.5 s host user time; dynrec_cmp_dword alone 5%.
  Done in 408dc9baa: dword ADD/SUB/CMP/AND/OR/XOR/TEST directly before a Jcc store the
  lazy flags inline (Doom -11%); 12bdb5b63: that Jcc jumps on the host flags (Doom -8%,
  now about 6.9 s / 32.5 G host cycles). Tested by cputest LJC1-6.
- Tried and dropped (2026-12-17): the same for dword INC/DEC (CF of the previous op
  inline when its type is known, else a LoadCF call) plus a look-ahead over up to 4
  MOV/LEA/PUSH/POP to the Jcc (Doom's column drawer has "dec; mov [mem],cl; jnz").
  dynrec_dec_dword and get_CF (1.4%) left the Doom profile and instructions went down
  1.2%, but host cycles did not (Doom 33.2 -> 33.0 G, inside the run-to-run spread of
  32.2-34.9 G) and Quake took about 2% more cycles (49.1 -> 50.2 G). The look-ahead
  alone changed nothing on Doom. Compare host cycles with perf stat over 4+ runs:
  user time and single runs vary by 5-8% on this machine.
Profile with a build configured like ./build (--enable-debug); a
--enable-debug=heavy build spends about 5% in DEBUG_HeavyIsBreakpoint and is
slower overall (18 s against 14.2 s here).

Measured 2026-12-16 on the Doom 1.9 shareware timedemo ("DOOM -nosound
-timedemo demo3", cputype=pentium, cycles=fixed 2000000, always "2134 gametics
in 184 realtics"; 14.2 s): translated code 46%, DOSBox-X functions 45%, code
cache stubs 4%. Candidates, largest first:

- [x] Return to C between blocks, about 21% (CPU_Core_Dyn_X86_Run 10.0%,
  MakeCodePage 7.0%, runcode entry/exit 4.1%). Near RET, JMP/CALL Ev, far
  branches and INT end the block with BR_Normal; only direct jumps are linked.
  Done in 873b3bf1a for x86-64 hosts: a stub looks linear CS:EIP up in dyn_dispatch
  (filled by the run loop) and jumps to the block; -18% host cycles on Doom.
  Not in heavy debug builds (breakpoint check). Emitting the lookup at each exit
  measured the same as the shared stub.
- [x] PUSH/POP always called dyn_stack_writed/readd (decoder.h dyn_push/dyn_pop),
  about 10% (7.1% + 2.8%). Done in 5ef73fc17 for x86-64 hosts: inline SS limit check
  plus the dyn_read_word/dyn_write_word TLB fast path; 9.4% fewer host
  instructions on the Doom timedemo. 32-bit hosts still call the helpers.
  Not covered by a test: PUSH/POP at the limit of a 32-bit (B=1) stack.
- [ ] Guest flags are saved with PUSHFQ and restored with POPFQ
  (gen_protectflags/gen_needflags, risc_x64.h) around every memory access and
  helper call. In the hottest block (14.7%, a memory polling loop) a quarter of
  its samples fall on the PUSHFQ. Ideas: LAHF/SETO + SAHF, or skip the save
  when the flags are overwritten before use (decode the block first).
  - [x] Restore: SAHF + ADD for OF instead of POPFQ (3a1cc0ddb), -2.9% host cycles on
    Doom. POPFQ kept for CPUs without LAHF/SAHF in long mode.
  - Tried: not saving again after a restore at conditional block exits
    (needflags + protectflags): no measurable gain, dropped.
  - [ ] Save: PUSHFQ costs about 2 cycles. LAHF/SETO would change the image
    format (gen_runcode init, exit stub, gen_save_flags, gen_needcarry, the 'F'
    call argument), estimated ~1%.
  - Not possible (checked 2026-12-16): skipping the save when a later
    instruction overwrites the flags. The exception and page fault exits
    (DynRunException/DynRunPageFault, the %F argument, decoder.h) take the guest
    flags from the saved image, and the save is emitted right before the memory
    access or helper call that can fault (#PF, #GP/#SS from the limit check),
    whose exception frame must hold the flags from before the instruction (a #PF
    restarts it). The inline fast path's own cmp/test clobber the host flags
    before the slow path, so the save cannot move there. Every block also starts
    with the cycle check exit, which needs them. Real mode without paging cannot
    be assumed at translation time: the same blocks run later in V86 mode with
    paging.
- [x] Profile after 873b3bf1a (cycles 42.5G, CPU 10.1 s): translated blocks 53%,
  stub page 18% (mostly the dispatch stub: the table and TLB handler loads and
  its one shared indirect jump), DOSBox-X functions 26% (PIC_RunQueue 7.7%,
  CALLBACK_Idle 6.1%). CPU_Core_Dyn_X86_Run and MakeCodePage dropped off the top.
- [x] PIC_RunQueue 7.7% after the dispatch stub (5.8% before): not the dynamic
  core. Nearly all of it (and CALLBACK_Idle 6%) was the disk I/O delay
  (diskio_delay, dos.cpp) spinning CALLBACK_Idle, ~13 emulated cycles per main
  loop trip. Fixed in eac0bf8d2: CALLBACK_IdleUntil halts the CPU until the next
  interrupt or the end time; -18% host cycles on Doom, same emulated timing.
- [x] Writes to pages that hold translated code always call
  CodePageHandler::write* (cache.h). Not visible in Doom; profile a real-mode
  program where code, data and stack share pages.
  Done in e1011c010 (the item below).
- [x] dynamic core cache block size (default 32): tried 64/128 (2026-12-16),
  no difference on Doom (35.0-35.8G host cycles for all three, 133.0G
  instructions, same result). Only 42 of 9688 translated blocks reach 32
  instructions and 3 reach 64. Default stays 32; a program with long
  straight-line code might still gain (CACHE_MAXSIZE 32 KB allows 128).

- [x] Port the inline code page write path from dynrec (gen_im_codepage_write,
  61b651288) to dynamic_x86: its CodePageHandler costs 38% in the same real-mode
  test that went 2.97 G -> 1.69 G host cycles on dynrec. Not yet measured on
  dynamic_x86.
  Done in e1011c010 (x86-64 hosts): dyn_codepage_write_inline (decoder.h) on the TLB miss path of
  dyn_write_byte/dyn_write_word checks the CodePageHandler vtable, write_map and
  fast_write (cache.h) and stores directly. A real-mode loop writing bytes, words
  and dwords next to its own code plus an immediate patch loop: 8.70 G -> 4.83 G
  host cycles, same checksum as the normal core. Doom unchanged (35.4 -> 34.9 G),
  doslib CPU tests and the Win95 code/paging test unchanged. Writes over translated
  code, ROM and page crossings still call C. 32-bit hosts unchanged.
- [ ] Cycle check at every block start: each block compares and branches on the
  cycle count. Checking only in blocks that can loop (targets of backward branches,
  the dispatch stub, indirect exits) would drop a compare+branch from straight-line
  blocks. Needs care: the exception exits and PIC timing rely on the count, and a
  chain of forward-linked blocks must still end at a check. Not measured.
- [ ] Superblocks: a block ends at every JMP/Jcc, so short loop bodies are split
  into several linked blocks, each with its own entry check and register flush.
  Following an unconditional direct JMP within the same code page into the block
  (until the 32-instruction limit) keeps the guest registers in host registers
  longer. Only 42 of 9688 Doom blocks reach 32 instructions, so there is room.
- [x] Done in all three cores, dynamic_x86 last:
  REP string instructions run one element per loop trip with a memory call and
  (since eb03acfad) a limit check per element. For REP MOVS/STOS with DF=0 whose
  whole range is inside one page and passes the limit once, a host memcpy/memset
  (no code page in the range) would do the lot. Same idea for dynrec
  (dynrec_movs*/stos*, which loop in C). Profile a workload with large REP MOVSD
  (VESA/mode X blits, DOS4GW memcpy) first.
  dynrec done in 743f55fa2: drc_movs_run/drc_stos_run (operators.h, all hosts) take runs of elements
  that stay in one page with a direct TLB read (source) and write (destination) pointer
  and do not wrap the index, and copy them on host pointers element by element in the
  same order (overlapping MOVSB keeps repeating the pattern); other elements still go
  through mem_read*/mem_write*. SI/DI are stored after each run, cycles as before.
  Generated test (STR.COM, 588 cases: b/w/d, a16/a32, DF 0/1, overlaps, page crossings,
  16-bit index wrap, destination in the code page; buffer checksum + SI/DI/CX) same on
  normal, dynamic_x86 and dynamic_rec at cycles 3000 and max. REP MOVSD/STOSB/MOVSW
  loop (RPB.COM): 1.78 s -> 0.42 s user time. LODS is still per element.
  dynamic_x86 done in d87c8825a: dyn_repstr_run (core_dyn_x86/string.h), called from 8 (MOVS) or 16 (STOS) elements
  on; the call for every count made short ones up to 2.5 times slower. RPB.COM 1.12 s -> 0.35 s, mode 13h screen copies
  0.68 s -> 0.25 s, Doom, Quake and Windows 98 0 to 3%. STR.COM has 852 cases now. Tested with 64-bit and 32-bit builds,
  Windows 2000, and the Recovery Console of XP; not with an installed XP.
  Normal core family done in 37bdca26d (core_normal/string.h, all 7 cores that include it):
  STRING_HOST_RUN at the top of the REP MOVS/STOS element loops; StrHostRun takes a run
  in one page with direct TLB pointers whose first and last element pass the same limit
  checks as the element loop (expand-up/down, EANoSegmentLimitMagic), capped by
  CPU_Cycles as the loop is (STOSB keeps the FD98 count_left exception); otherwise the
  element loop runs and faults as before. STR.COM same on normal, simple, prefetch and
  486; a protected-mode test (SLM.COM, 360 cases near the limit of an expand-up and an
  expand-down segment, 278 with #GP: SI/DI/CX at the fault and after) same as the old
  build on normal, prefetch, dynamic_rec and dynamic_x86. RPB.COM: 3.41 -> 3.06 s at the
  default "interruptible rep string op" (-1 = 4 elements per execution, so each run is
  at most 4), 1.66 -> 0.38 s with it at 0. A larger default would let the runs pay
  off, at the cost of IRQ latency during long REPs (the reason for the setting).
- [x] Profiles of protected-mode Windows workloads (2026-12-16 to 20, below). Left: segment loads, far CALL and RET
  still call C. The question was: Win98 boot/desktop and a Win32 game would show the cost of paging TLB
  misses, ring transitions and V86 INT reflection (all in C), and how often the 8 MB
  code cache (CACHE_TOTAL, 512 CACHE_PAGES) fills and resets (the "Cache full
  restarting" message is commented out; count it). Same for dynrec.
  First profile (2026-12-16): Windows 95 boot to APM power-off (SHUT.EXE in
  run=, cycles=max, about 89 s; perf -F 300, higher rates make the intermittent
  shutdown hang below more likely). dynamic_x86: translated code 27.5%,
  PIC_RunQueue 18%, normal core 8% (V86 and untranslated code), dh_fpu_copy_to_common
  5.4%, CALLBACK_Idle 5.3%, CPU_SetSegGeneral 4.7%, CPU_CALL/RET 5.5%, CPU_CLI 1.9%.
  PIC_RunQueue + CALLBACK_Idle were the INT 13h disk wait (IDE_BIOS_DiskAccess)
  spinning CALLBACK_Idle: now CALLBACK_IdleUntil (45c29c391), 331.8 G -> 260.1 G host cycles
  for the same boot. dh_fpu_copy_to_common (5.8% after that fix) was the copy of
  the host FPU state on every switch to the normal core (BIOS callbacks, V86
  code): now only when translated code loaded the state since the last copy
  (state_dirty, 53b0b6c7a, set by the fpu_restore stub); 4 M INT 16h callbacks with some FPU
  use at fixed cycles: -9% host cycles. Note: at cycles=max the host is busy for
  the whole boot either way, so host cycles there only show waits removed (halts),
  not faster code; the saved time shows up as more guest idle loop (CPU_STI).
  Still open: segment loads and far CALL/RET in C.
  Code cache, counted 2026-12-19 (dynamic_x86, Windows 98 boot to power-off with 10 s at the
  desktop, 32-36 s): the 8 MB cache (about 8500 blocks) fills 136-140 times, and 1.01-1.05 of
  1.16-1.20 million translated blocks had been translated before. Translating takes 11-13% of
  the run's TSC ticks (14.8-19.1 of 131-144 billion). Doom fills it once, Quake never.
  With CACHE_TOTAL 32 MB (CACHE_PAGES, CACHE_BLOCKS raised with it): 9 times, 303000 blocks,
  4.3 billion ticks; 64 MB: 3 times, 202000 blocks, 2.9 billion. The 512 code pages run out
  too (5552 times at 8 MB, never with 2048).
  - [x] A larger cache showed a bug: code written directly to memory (DMA, DOSBox-X's
    callback area) did not discard old translations; Windows 98 ended DOSBox-X with 64 MB.
    MEM_CodeWritten(), src/tools/cputest/dmacode/run.sh.
  - [x] 32 MB, 2048 pages and four times the block records on 64-bit hosts, both dynamic cores
    (32-bit hosts keep 8 MB). Windows 98 boot to power-off, host user time: dynamic_x86
    15.3-15.9 -> 14.2-14.3 s; resident memory 256 -> 282 MB. (dynamic_rec runs Windows 98 in the
    normal core on x86 hosts, 0.4% of samples in translated code, so it was tested with
    cputest and the DOS games only.) Doom and Quake: no difference above the noise (host not idle).
    Block records and page handlers are made when first needed, so cache_reset() only clears
    the used ones: 4000 FPU mode changes 2.5 -> under 0.05 s (dynamic_x86), 1.3 -> under 0.05 s
    (dynamic_rec). 64 MB saves only another 1% of the time. Also tested with a 0.5 MB cache and
    24 pages (cputest, Windows 98 boot). Not tested: 32-bit, ARM64 and Windows hosts.
  - [x] The other direct writes (phys_write*(), MemBase) went through one by one. Code: ATI ROM
    paging (1320 of 1440 calls ran the wrong page, dmacode/run.sh), LOADROM/BIOSTEST/PCjr
    cartridges, N88-BASIC ROM, IPX and VCPI blocks, BOOT's memory clearing, all now with
    MEM_CodeWritten(); the BIOS and VGA BIOS of a reboot: first 1088 KB before each
    DOSBOX_RunMachine() and at the end of POST. Data only, left alone: page tables, fonts,
    audio buffers, ACPI/PnP/disk tables. Only DMA and ATI paging have a test of their own.
  - [x] perf profiles with dynamic_x86, 2026-12-20. Windows 98 boot to power-off: translated code
    53% (VMM and VxDs 30%), CPU_* helpers (segments, flags) 7%, translating 7%, normal core 6%,
    FPU state 5%, events 5%, paging 3%, host kernel 3%, limit check slow path 2%. The Sims on
    Windows 95 (120 s from loading to the neighborhood screen): translated code 53%, limit
    check slow path 28%, S3 blitter 6%.
    Limit check: the DS of Win32 programs is an expand-down segment in Windows 95, which always
    took the C call. Now inline with a moved base (Segs_check, regs.h): host user time for 90 s
    of The Sims (cycles=300000) 53-54 -> 42-45 s. Test: cputest SLO, also right on KVM.
    Tried and dropped: not converting the FPU state back after the normal core when it did not
    change. 2.5% fewer instructions in The Sims, but no less time (in 5 of 5 pairs more).
  - [x] The same for dynamic_rec on x86-64, 2026-12-20: operands, PUSH/POP (one more
    subtraction for every stack access), string range check. A loop through an expand-down
    segment 1.6 -> 0.58 s, as fast as expand-up (dynamic_x86 1.0 -> 0.5 s). Doom, Quake,
    FastDoom: medians within 1%. No real Win32 program measured.
  - [ ] The same for the ARM64 backend, where dynamic_rec runs Windows 95 too. Not done; it can be tested on the
    user's MacBook (M1) now.
    risc_armv8le.h: in gen_im_seg_check take access, base and limit from Segs_check instead of
    Segs_fast, Segs.phys and Segs.limit (the flat bits stay in Segs_fast); in gen_stack_inline
    check the linear address against Segs_check as risc_x64.h does. The C parts
    (dynrec_seglimit, dynrec_string_range_ok) are shared and done.
  - [x] STI in dynamic_x86, 2026-12-20. Counted by reason, 71 of 84 million exits from translated
    code in the Windows 98 boot, and 89 of 142 million in The Sims, were STI going to the normal
    core for its delay of one instruction. It is translated now: the next instruction is always in
    the same block, and with an interrupt waiting the normal core runs it alone. Old path kept for
    STI in the last 16 bytes of a page, in a full block, and after another STI. The Sims (90 s):
    40.4 -> 37.4 s of host time; the Windows 98 boot: not known (timed at cycles=max).
    The test (cputest/stidelay) also found an old bug in the normal, full and dynamic cores: a
    time slice ending at the STI let an interrupt in without the delay (CPU_STI_SliceEnd).
  - [x] BT, INS and OUTS are done, see below.
    Exits left before BT was translated (Windows 98 boot / The Sims, millions): INSD (6D) 7.1 / 18, BTS/BT
    r/m,imm (0F BA) 3.2 / 6.4, BT r/m,r (0F A3) 0.03 / 24, INT (CD) 0.2 / 2.1, OUTSD 0.7 / 0.5.
    BR_Normal 13 / 20: far transfers and blocks whose target was not in the dispatch table, not
    looked into.
  - [x] BT/BTS/BTR/BTC in dynamic_x86, 2026-12-20 (dyn_bit_test). The Sims (90 s, cycles=300000):
    33.8 -> 31.6 s of host time. Windows 98 boot: no change at cycles=fixed 200000. (At cycles=max
    host time does not compare two builds: the faster one runs more guest instructions.)
  - [x] INS/OUTS in dynamic_x86, 2026-12-20 (dyn_io_string). The Sims (90 s): 18.3 million INSD
    elements now take 167,000 calls; 68,000 elements (0.4%) still go to the normal core, written to
    pages with translated code. Host time 31.6 -> 31.0 s; Windows 98 boot 8.7 -> 8.4 s, within the
    noise. Test: IOS in src/tools/cputest. Each dword still goes through IO_ReadD and the
    IDE handler; the cost of that was not measured.
  - [x] BR_Normal exits of dynamic_x86, 2026-12-20: 26.2 of 27.0 million in The Sims (90 s) and 8.3 of
    8.5 million in the Windows 98 boot were collisions in dyn_dispatch (2048 entries). With 4096:
    1.1 of 1.9 million in The Sims. Host cycles (perf stat, one run each): 149.6 G with 2048, 148.2 G
    with 4096, 150.4 G with 16384, 154.9 G with 65536. The rest: 0.75 million with the page not in
    the TLB.
  - [x] The same table in dynamic_rec (drc_dispatch), 2026-12-20, The Sims 90 s with paging on:
    BR_Normal exits 26.7 million with 2048 entries (26.4 collisions), 1.63 with 4096 (1.31), 1.03
    with 16384 (0.54). Host user time over 2-3 runs each: 60.0-63.3 s with 2048, 58.3-63.1 s with
    4096, 58.4-62.7 s with 16384 (noisy). x86-64 now has 4096 entries; risc_armv8le.h still 2048
    (not measured there).
  - [ ] Exits left in dynamic_x86 (The Sims / Windows 98 boot, millions): the normal core for one
    instruction 2.5 / 0.9, IRET 2.2 / 0.7, callbacks 0.8 / 0.6.
  - [x] Callbacks of the Windows 98 boot, 2026-12-20: 7.9 of 8.4 million were CALLBACK_Idle() in
    RunIdleTime(), the wait of INT 17h AH=01h (IO.SYS initializes the printer), in host time. Now
    CALLBACK_IdleUntil(). Boot host time 9.2 -> 9.1 s, within the noise. Another 0.5 million are the
    boot loader polling INT 16h for 50 ms: the guest's own loop, left alone.
  - Profile of The Sims (perf, 90 s, dynamic_x86, 2026-12-20): translated code 66%, of which the block
    dispatch stub 7.4% of all time. In C++: S3 blitter 6.9%, mem_readd/mem_writed 6.3% (PUSHA/POPA),
    CPU_PUSHF/CPU_POPF 3.2%, translator about 2%, FPU control word about 0.9%.
  - [x] PUSHA/POPA/LEAVE in dynamic_x86, 2026-12-20 (dyn_pusha, dyn_popa, dyn_leave): with the stack limit
    check, one call for the 8 registers. mem_readd/mem_writed 6.3% -> dyn_pusha/dyn_popa 2.3% in the
    profile, but host time the same (32.9 -> 32.7 s, noise): most samples were on the first
    instruction of mem_readd, a wait for earlier work that is now counted elsewhere. Small
    functions with few instructions in a profile overstate what can be saved.
  - [x] The same stack limit check in dynamic_rec, 2026-12-20 (dynrec_pusha, dynrec_popa, dynrec_leave):
    STF of src/tools/cputest ended in a reset there, now it gives the results of the other cores.
  - [x] CPU_PUSHF/CPU_POPF (3.2% of The Sims), 2026-12-20: not inlined. 74% and 84% of their samples are
    on the first instruction, a wait for earlier work. An inline PUSHF saved about 0.7% of the host
    cycles (best runs, 128.2 -> 127.2 G, close to the noise) and CPU_CLI went from 0.7% to 2.9% of the
    profile. It would also need a check for V86 mode, which blocks are not keyed on. Found on the way
    and fixed: no stack limit check, and PUSHF over the next instruction ran the old one in the
    dynamic cores. STF covers both, also in ring 3.
  - [x] XGA_BlitRect (S3) a row at a time, 2026-12-20 (XGA_BlitRectRows): The Sims 30.7 -> 28.1 s of host
    time, 8%. 2 million random blits (all mixes, overlaps, scissors, 8/15/16/32 bpp) gave the same
    video memory as the pixel loop. Still pixel by pixel: color compare, video memory as the mix
    select, 4 bpp, the 8514/A and Mach8/Mach32, pattern fills, rectangle fills.
  - [x] The other waits of the BIOS and DOS with a known end time use CALLBACK_IdleUntil() too, 2026-12-29:
    the beep (int10_char.cpp, dev_con.h for PC-98) and slow scrolling on PC-98 (dev_con.h). Host CPU time
    for 40 beeps, 13.3 s: cycles=max 11.7 -> 0.6 s, 100000 cycles 8.3 -> 0.6, 3000 cycles 0.9 -> 0.6. Same
    length, timer ticks and tone; also in V86 mode (EMM386) and with core=kvm (20 beeps: 6.3 -> 0.5 s).
  - [x] 32-bit x86 hosts, found with the 32-bit build of 2026-12-20: dynamic_rec crashed at MUL/IMUL
    of a dword since f8e8bfbf7 (stack cleanup of a fastcall helper), and dynamic_x86 did not check
    the segment limit of 64/80-bit FPU operands. Run src/tools/cputest/run.sh on a 32-bit build
    after changes to the dynamic cores.
  - [x] Windows 2000 setup from its four boot floppies stopped with STOP 7B (INACCESSIBLE_BOOT_DEVICE)
    when the kernel started, second value C0000167 with "[fdc, primary] enable=true": the R=1 result of
    the floppy controller, see "Floppy controller and Windows". It gets to "Welcome to Setup" now (KVM).
    Without a floppy controller C0000034 is expected, the kernel reads the disk through it.
  - [x] dynamic_x86: DOSBox-X crashed (jump to address 0) in the graphical part of XP Setup, in 2 of 2
    starts, 2026-12-24. The check of what follows a LOCK prefix (92d57ece6) read past the end of the
    page; when that page is not present, the page fault left the translation, and the half made
    block stayed in the cache and ran later. The normal core runs the instruction near the end of a
    page now, as dynamic_rec already did. Test: src/tools/cputest/lockpage.asm. core=kvm uses
    dynamic_x86 while a guest draws; one STOP 8Eh (C000001D, at a CMPXCHG8B) in XP Setup in 3 KVM
    starts before the fix may have been this too, 0 in 6 since, but that is not proven.
  - [x] LOCKPAGE failed on dynamic_rec too, 2026-12-24, for another reason: INVLPG did not read the
    SIB byte and displacement of its operand, so the bytes of the address ran as instructions
    (INVLPG [reg] was right). dynamic_x86 leaves INVLPG to the normal core.
  - [x] dynamic_x86: a translated block that continues on the next page, and a direct jump or call linked
    to a block on another page, did not notice that the guest had mapped another page there or none,
    2026-12-24. A block across two pages is entered through a check of the TLB (gen_crosspage_entry),
    a link to another page has one too (gen_jmp_link_checked). Links within a page and blocks on one
    page are as before. Test: src/tools/cputest/pagelink.asm. No difference on Doom, Quake and the
    Windows XP boot.
  - [x] dynamic_rec: the same problem, 2026-12-24. x86-64 and x86 check inline as dynamic_x86 does
    (DRC_PAGE_CHECK; the check of a link is in a stub, in both cores, because short jumps go over the
    exits of LOOP and Jcc). Other backends with DRC_PAGING_SAFE (ARM64) leave to another page through
    the dispatch stub and check a block across two pages with dynrec_next_page_ok().
  - [x] dynamic_rec: an instruction dropped at a page that is not present was still decoded (as zeros,
    an ADD) and removed the flags of the instructions before it: CMP | JZ in ntdll.dll, XP restarted
    during its boot once the check above made this path common. InvalidateFlags() leaves the code alone now.
  - [x] 32-bit hosts: dynamic_rec had no page fault restart, PAGELINK failed at the EIP of the fault
    (the start of the block). Done for x86 in ffb02d808, PAGELINK passes (2026-12-28).
  - [x] The ARM64 build of this: Windows 10 runs from its start to power-off on the M1, and the programs of cputest pass
    there (2026-12-28). ARMv4-v7 and MIPS are unchanged, with "use dynamic core with paging=auto" they
    use the normal core for a booted guest with paging.
  - [x] dynamic_rec on 32-bit x86 hosts: PFSWITCH ended DOSBox-X ("Illegal descriptor type 0 for int
    8"), the page fault restart was only for x86-64 hosts (2ccd0e8e0). Done in ffb02d808. Checked with
    a 32-bit build of eb8a9dba5 (2026-12-28): the programs of cputest/run.sh, 188 with their CPU types, on normal,
    dynamic_x86, dynamic_rec and dynamic_nodhfpu give the results of a 64-bit build.
  - [x] dynamic_rec: LGDT, LIDT, INVLPG, LLDT and LTR at CPL 1-3 and undefined forms of 0F 00, 0F 01
    and FE ended DOSBox-X, 2026-12-24. The CPL was checked when the code was translated, not when it
    ran. They go to the normal core now. dynamic_x86 ran the operand of undefined FE forms as code,
    and the normal core raised no #UD for 0F 01 /5. Test: src/tools/cputest/privop.asm, the same
    result on KVM.
  - [x] core=full differed in PRIVOP: no #UD for the undefined forms of FE, FF, 0F 01 and 0F BA, and it
    read the operand of INVLPG, 2026-12-24. The other cores ended DOSBox-X at 0F BA /0 to /3.
  - [x] LTR with a null selector must raise #GP(0) (Intel manual), CPU_LTR() accepted it, 2026-12-25.
    The error codes of LTR and LLDT had the RPL bits, and SLDT gave 0 after LLDT with selector 1 to 3.
    Test: src/tools/cputest/ltrsel.asm, the same result on KVM.
  - [x] GetDescriptor() (cpu.h) only compared the first byte of a descriptor with the limit of the
    GDT, IDT or LDT, the CPU raises #GP if any of the 8 bytes is beyond it, 2026-12-25. A task switch
    to a TSS with a null LDT selector kept the old LDT, and one to a virtual 8086 task never loaded
    the LDT. Test: src/tools/cputest/dtlimit.asm, the same result on KVM.
  - [x] A task switch to a TSS with an invalid LDT, SS or data segment selector ignored the error, and
    one with an invalid CS ended DOSBox-X, 2026-12-25. They raise #TS, #NP or #SS in the new task now,
    as the Intel and AMD manuals say. LLDT accepted a selector of the LDT itself. Test:
    src/tools/cputest/tsfault.asm. KVM is no reference for this: it emulates task switches in software,
    raises #GP, and core=kvm stays in a loop if a CALL switches to such a task.
  - [x] An invalid TSS ended DOSBox-X (E_Exit in CPU_SwitchTask()), 2026-12-25: #GP, #TS for IRET,
    #NP if not present, #TS if too short. Task gates had the checks of call gates and refused a TSS
    with a DPL below the CPL. JMP and CALL to a descriptor of a wrong type ended DOSBox-X as well.
    Test: src/tools/cputest/tssbad.asm.
  - [x] Other invalid descriptors ended DOSBox-X, 2026-12-25: the gate, CS and SS of interrupts, SS of
    call gates, CS and SS of far RET and IRET. They raise the exceptions of a real CPU. RET accepted a
    descriptor of type 0 (workaround for dxdiag in Windows 9x, issue 2414), now #GP. Interrupts in
    virtual 8086 mode work through 16-bit gates. Test: src/tools/cputest/baddesc.asm, compared with KVM.
  - [x] The limit of the TSS was not checked when SS:ESP of an inner level is read from it, 2026-12-25:
    #TS(TSS selector). Test: src/tools/cputest/tsslim.asm, compared with KVM.
  - [x] CPU_IO_Exception() only compared the start of the I/O permission bitmap with the limit of the
    TSS, not the bytes of the port, and read the offset at 66h without a check, 2026-12-25. The same
    for the offset in the VME interrupt redirection. core=full did not check the permission for INS
    and OUTS. Test: src/tools/cputest/iolim.asm, compared with KVM.
  - [x] Windows 98: a batch file in WIN.INI run= that starts a Win32 program sometimes ends with
    "Insufficient memory" (first seen with dxdiag of DirectX 7a). Found 2026-12-25: a race in Windows
    during its startup, no memory problem and no sign of a DOSBox-X bug.
    - 8 of 245 boots on core=normal and dynamic_x86 with the start as first command of the batch file,
      none of about 77 on kvm, where the first start came later (22 s instead of 17 s after the boot).
    - A DOS window starts a Win32 program through CONAGENT.EXE. VCOND gives it a console number from
      its table of console records (one per DOS window, C032D6D8 in this image). If the window has no
      record yet, VCOND passes FFh and CONAGENT prints "Insufficient memory".
    - Logged INT 21h calls and that table: in both failing boots with this log there was no record at
      the failed starts, and the next start worked as soon as there was one (about 20 ms after the last
      failure). The free DOS memory is the same in good and bad boots.
    - Workaround: wait in the batch file (choice /c:y /t:y,25) before the first Win32 program.
  - [x] Windows 98: rare blue screen during startup, "fatal exception 0E at 015F:BFF72170" (first seen on
    dynamic_x86). Found 2026-12-25: a race in the startup code of KERNEL32, no sign of a DOSBox-X bug.
    - 2 of 398 logged boots, on a busy host: 1 of 257 on dynamic_x86, 1 of 141 on normal.
    - BFF72170 is the first instruction of a new thread (POP DS from its own stack). The stack is in
      the private memory of the process, but the thread runs in another memory context: the page
      directory entry is 00005000 (not present) in the guest's own tables.
    - The init code (BFFC67DD) creates the memory context of the first process and switches to it
      (VxD calls 00010006h and 0001000Bh), then calls BFF86411, which is not in memory yet: page
      fault and disk read. VWIN32 is told the context of the main thread only later (002A000Ch). If
      another thread runs in between and switches to the system context, VWIN32 can not switch back.
    - That happened in 5 of 170 boots where the log covers it. In 4 of them a later thread switch
      put the right context back in time; in the crash there was none before the first CreateThread
      (stack allocated in the wrong context, thread started in the right one).
    - Making that disk read 400 ms slower did not cause the crash in 8 boots: the other threads do
      not run at fixed times. Not seen on a real machine or compared with one.
  - [x] core=kvm: VMCALL (0F 01 C1) at CPL 0 reset the guest on an AMD host instead of raising #UD. Fixed on 2026-12-27
    with KVM_CAP_DISABLE_QUIRKS2, also MONITOR and MWAIT. Left: the host's own hypercall instruction (VMMCALL on AMD)
    does nothing but return an error in EAX, KVM has no switch for that. Test: VMOPS.
  - [x] The x87 instruction and operand pointers (FIP, FCS, FDP, FDS, FOP), 2026-12-25: only an unmasked
    exception updated them, now every x87 instruction except the control ones does, on all cores. The
    dynamic cores store the operand address for each memory operand, the rest once per block (fpu_last
    in include/fpu.h). Cost: about 1% of Quake (dynamic_x86, 6 runs each, best runs equal), up to 9% of
    loops that only have x87 instructions. The formats in real mode are fixed too. Test:
    src/tools/cputest/x87last.asm, the same as on the host CPU with KVM.
  - [x] dynamic_x86, 2026-12-25 (found with that test): an exception that was unmasked, then masked by
    FNSTENV or FLDCW, moved the FPU state to the host FPU, whose FNCLEX and FNINIT do not lower IRQ 13.
- [x] FPU instructions called FPU_CoprocessorException (MMX:
  MMX_CoprocessorException) in C before every one, with the register flush of a
  call: 0.7% of Quake as the function alone. Done in e115dee0c: dyn_coproc_check_inline
  (decoder.h) tests CR0.EM|TS inline and branches to a coproc_exception stub that
  calls the check and DynRunException only when a bit is set (both checks raise
  an exception exactly then). FPU loop (FLD/FMUL/FADD/FSTP, fixed cycles): 197 G
  -> 102 G host cycles; Quake timedemo at fixed 300000 cycles 224 G -> 216 G;
  a test with CR0.TS/EM set before FPU and MMX instructions (1126 #NM) gives the
  same counts on normal and dynamic_x86.
- [x] Host FPU memory operands went through C helpers (FPU_FLD_32 -> mem_readd:
  16% of an FPU loop profile after the coprocessor check change). Done in 4fad2fb7f: 16 and
  32-bit operands (FLD/FST/FSTP dword, FILD/FIST/FISTP/FIADD.. word and dword,
  FNSTSW m16; FLDCW/FNSTCW stay in C) use dyn_read_word/dyn_write_word through
  dyn_dh_fpu.temp (dh_fpu_read_temp/dh_fpu_write_temp): inline TLB path, segment
  limit check (the helpers had none), page faults as other accesses. FPU loop
  102 G -> 65 G host cycles; Quake at fixed cycles 210.2 G -> 207.5 G. 64 and
  80-bit operands (FLD/FST qword, tword) still call C (two or three accesses).
- [x] MMX memory operands still call MMX_LOAD_32/64 and MMX_STORE_32/64 in C
  (dyn_mmx.h) the same way; the register forms already run as host MMX
  instructions. Same change as the FPU operands (64-bit: two dword accesses).
  Done in 994d9e584: dyn_mmx_load_tmp32/64, dyn_mmx_store_tmp32/64 (dyn_mmx.h). 64-bit operands
  (x86-64 hosts; 32-bit hosts keep the C calls): one 8-byte segment limit check,
  two dword accesses (EA, EA+4), and for loads the halves combined in a 64-bit
  register and stored to mmxtmp at once. Two dword stores read back by the 64-bit
  MMX operand missed store forwarding: that stall was 55% of the loop after the
  first version (54.2 G -> 46.8 G only), 23.7 G with the single store. The C
  helpers had the same stall and no limit check (a MOVQ at offset FFFCh in real
  mode gave no #GP; now it does, as on the normal core).
- [x] FPU 64-bit operands (FLD/FST/FSTP qword, FILD/FISTP qword) still call
  FPU_FLD_64/FPU_FST_64 in C, which write dyn_dh_fpu.temp as two dwords that the
  host FLD qword reads back: the same store forwarding stall. Same change as the
  MMX operands; doubles are common in C code.
  Done in 279f7b470: dh_fpu_read_temp64/dh_fpu_write_temp64 (dyn_fpu_dh.h), x86-64 hosts.
  Double-precision loop (FPD.COM, fixed 2000000): 250.7 G -> 68.5 G host cycles.
- [x] Segment limit checks of FPU memory operands, the same in all cores that
  check limits (user decision, 2026-12-17: keep the dynamic_x86 checks and add
  them to the normal core). Done in 279f7b470. Before, the normal core's FPU code (fpu.cpp, through
  mem_read*/mem_write*) never checked, dynamic_x86 checked only the 16/32-bit
  forms it translated, and its stores ran the host FSTP before the check (a
  fault after the pop). Now FPU_EAOperandSize (fpu.h) gives the size per escape
  and reg (FLDENV/FSTENV 14/28, FSAVE/FRSTOR 94/108 bytes); the normal, 286 and
  prefetch cores check in FPU_ESC/FPU_ESC_SIZE (Core_FPUEALimitCheck, seglimit.h)
  and dynamic_x86 (both FPU paths) right after dyn_fill_ea
  (dyn_fpu_ea_limit_check), before any host FPU instruction. FPL.COM (35 forms
  at the last fitting offset and one past FFFFh): 24 faults with the same FPU
  status on normal, 386, 486_prefetch, dynamic_x86 and dynamic_nodhfpu. The
  simple and 8086 cores have no limit checks (by design); the 286 cores give no
  fault for a word at FFFFh in real mode either, so none for FPU operands.
- [x] dynamic_x86 on 32-bit hosts: the x86 code generator checked limits only
  inside each memory access (dyn_seglimit_check_x86), and dyn_fpu_ea_limit_check
  was a no-op there. It checks the whole operand now, as on x86-64 (df594e224).
- [x] dynrec FPU operands: FPL.COM gives 16 of the 24 faults and a different FPU
  status hash (state changed before some faults). Same treatment as dynamic_x86
  (check the whole operand after the EA, before the FPU operation).
  Done in 21e5b648d: dyn_fpu_ea_limit_check + mem_check_seg_drc (core_dynrec/decoder_basic.h)
  after every dyn_fill_ea of both FPU paths (dyn_fpu.h, dyn_fpu_dh.h); the forms
  that computed the address into FC_OP1 (FLD m32, FILD m32/m16/m64, FLD m64,
  FNSTSW m16, FBLD) bypassed the limit machinery and now use FC_ADDR. FPL.COM:
  24 faults, same FPU status as normal, with the host FPU path and with fpu=287
  (C path, 0 faults before). The check is inline on x86-64 (gen_seg_limit_inline,
  risc_x64.h; C only for the other cases): with the C call alone Quake timedemo
  on dynrec lost 4% (135.7 -> 129.3/130.5 fps); inline 136.4/134.4 -> 133.1/135.3
  fps (noise), double loop (FPD.COM) 246.7 G -> 247.6 G host cycles.
- [x] dynrec host FPU path: dh_read_temp writes the buffer as dwords that the
  host FLD qword/tword then reads back (store forwarding stall, the one fixed in
  dynamic_x86 by 279f7b470): the double loop costs 248 G host cycles on dynrec
  vs 67 G on dynamic_x86. Now that the whole operand is checked up front, an
  8-byte operand could be read as one 64-bit value (or two dwords combined in a
  register and stored once).
  Done in e5d901e6b: gen_im_read_q (risc_x64.h, one 64-bit load through the TLB pointer and
  one 64-bit store to the buffer when the 8 bytes are in one page) and
  dh_read_temp8_drc (C slow path, one 64-bit store) for 8-byte operands and the
  first 8 bytes of FLD/FBLD m80. Double loop (FPD.COM, dynrec): 248.6 G ->
  101.3 G host cycles; Quake timedemo on dynrec 133.0/132.6 -> 135.0/135.9 fps.
  m80 loads still store 8 + 2 bytes (rare).
- [ ] dynamic_x86 only (dynamic_rec has it for FPU reads, e5d901e6b, see above):
  A 64-bit access in the generated code (one TLB check, one 64-bit host load
  or store when the 8 bytes are in one page, C otherwise) would replace the two
  dword accesses of MMX and FPU qword operands.
- [x] mem_readq/mem_writeq (mem.h) are two out-of-line mem_readd/mem_writed
  calls, each with its own TLB lookup. On 64-bit hosts an inline version like
  mem_readd_inline (one lookup when the 8 bytes are in one page, host_readq for
  a host pointer, the handler or two dwords otherwise) would speed up the C FPU
  code: normal core doubles, 64-bit integers, FSAVE/FRSTOR registers (14 call
  sites in fpu.cpp), and SSE later.
  Done in b46b1bf90: mem_readq_inline/mem_writeq_inline (paging.h), mem_readq/mem_writeq
  out of line in memory.cpp; LoadMq/SaveMq of the normal, 286, prefetch and
  simple cores use them. Any host (host_readq/host_writeq; the big-endian
  branch of mem.h had no host_readq, added). Measured: normal core MMX loop
  (MMB.COM) 129.1 G -> 125.9 G host cycles (-2.5%); normal core double loop
  unchanged within noise (the FPU arithmetic in fpu.cpp dominates).
- [x] dynamic_nodhfpu (dynamic_x86 without the host FPU): NMT.COM printed FPU
  result 0D2F instead of 8000. No longer seen (2026-12-28): the x87, MMX and SSE
  programs of src/tools/cputest and the new XMIX give the normal core's results.
  NMT.COM itself was not kept, so which change fixed it is not known.
- [x] SSE and SSE2 no longer end the block (5b0dfea70, 2026-12-27): the translated code calls CPU_MediaInsn, which computes
  with the host's SSE2 (sse_fp.cpp). Times are in the part about SSE below. Not done: SSE as host instructions within
  the block, as dynamic_rec has them on ARMv8.
- [ ] FWAIT still calls FPU_WaitException in C each time (#NM needs CR0.MP and
  TS both set, so a one-bit test cannot take the exception path); a stub that
  calls it and jumps back would do. Rare in 387+ compiler output; count first.
- [ ] 32-bit x86 hosts: the dispatch stub (873b3bf1a), inline PUSH/POP (5ef73fc17)
  and SAHF restore are x86-64 only.

# Dynamic recompiler (core=dynamic_rec) speed

Measured 2026-12-16 on x86-64 (Ryzen 9 7940HS), release-style build of main-ai 0c4a15eca:

| Workload | dynamic_x86 | dynamic_rec |
|---|---|---|
| Doom 1.9 timedemo demo3, cycles fixed 2000000 | 35.5 G host cycles, 133 G instructions | 104.6 G host cycles, 381 G instructions |
| Quake 1.06 timedemo demo1, cycles max | 189.5 fps | 41.9 fps |

Both give the same Doom result (2134 gametics in 184 realtics). Profile shares (perf):

| | Doom | Quake |
|---|---|---|
| Translated code | 32% | 10% |
| Memory access C helpers (mem_read*_seg_drc ...) | 27% | 18% |
| FPU emulation in C | - | 39% |
| Lazy flag evaluation (get_ZF, dynrec_get_nzf ...) | 12.5% | 4% |
| Run loop + block lookup (MakeCodePage, FindCacheBlock) | 9% | 3% |
| Stack helpers (dynrec_push/pop_dword, dynrec_stack_faults) | 8.5% | 4.5% |

On x86-64 hosts dynamic_x86 is already faster; dynrec matters mostly on ARM, so the
inline paths below also need risc_armv8le.h work (not testable on this machine).
Dynrec on x86-64 and ARM64 runs paging guests (Windows 9x) since 2026-12-20; the other
backends fall back to the normal core for a booted OS with paging.

  - [x] Inline memory fast path: every guest access calls a C helper (mem_readd_seg_drc
    alone is 14% of Doom). Emit the segment limit compare and the TLB lookup inline,
    calling C only on a miss, as dynamic_x86 does (dyn_seglimit_emit).
    Done in 790c19347 for x86-64 hosts (gen_mem_inline in risc_x64.h): Doom 102.9 G ->
    84.7 G host cycles, Quake 44.2 -> 45.9 fps. The RMW reads (ADC/SBB, RCL/RCR to
    memory) and POP r/m keep the C path. ARM64 (risc_armv8le.h) still calls C.
  - [x] FPU: every x87 instruction goes through the C FPU (fpu.cpp). fpu_Push (9%) and
    FPU_FXCH (5.5%) are tiny functions, so look at the 80-bit copies and per-instruction
    exception checks first. Larger: a host FPU path for the x86/x86-64 backends.
    Done in 3c3b74011: the checks after each x87 instruction are inline (x86-64), Quake
    50.0 -> 53.0 fps. Left, in the shared fpu.cpp: fpu_Push 11%, FPU_FXCH 7%,
    CheckInputs 6% of Quake. perf ls_bad_status2.stli_other counts about 1.2e9
    store-to-load conflicts per 60 s of Quake, mostly in fpu_Push and CheckInputs: the
    16-byte copies of FPU_Reg_80 (the value written as 8+2 bytes or by fstpt) and
    partial-width read-modify-writes of fpu.sw bitfields (TOP, C1) next to 16-bit loads.
    Copying only raw.l/raw.h of the input in fpu_Push alone gave no measurable gain.
    Copying all register values as 8+2 bytes in fpu.cpp removed fpu_Push from the
    conflict samples but gave no fps change either (reverted). dynamic_x86 without its
    host FPU path (core=dynamic_nodhfpu) runs Quake at 55.7 fps, so nearly all of its
    lead was that path. Done in 5a55d6bc8: host FPU path for the x86-64 backend
    (dyn_fpu_dh.h), Quake 52 -> 137 fps. Open: no option to turn it off (like
    core=dynamic_nodhfpu); port I/O flushes and reloads the state (dh_fpu_load 1.6%
    of Quake, PIT reads).
  - [x] Lazy flags: conditional jumps call get_ZF() etc. (8% in Doom). When the
    CMP/SUB/TEST that set the flags is in the same block, compute the condition inline.
    Done in 2e86c8e83 for x86-64 hosts (gen_branchflag_inline, run-time check of
    lflags.type): Doom 88.4 G -> 70.6 G host cycles. Not inline: PF conditions, CF
    conditions after INC/DEC, ADC/SBB/NEG/shifts. Found on the way: SAHF lost OF after
    a flag-setting instruction in the same block (fixed in 91a48d3a5).
  - [x] Block dispatch: RET, indirect jumps, far transfers and INT return to
    CPU_Core_Dynrec_Run (MakeCodePage + FindCacheBlock). Add the lookup table and stub
    used by dynamic_x86 (873b3bf1a).
    Done in 4e3011a8b for x86-64 hosts (drc_dispatch, stub in the link block page): Doom
    62.0 G -> 53.2 G host cycles, Quake 48.3 -> 50.0 fps. After the four x86-64 items
    Doom is 102.9 G -> 53.2 G (dynamic_x86: 35.5 G), Quake 44.2 -> 50.0 fps.
  - [x] Stack: dynrec_push_dword/pop_dword/stack_faults (8.5%) should use the inline
    memory fast path once it exists.
    Done in 75b41c476 for x86-64 hosts (gen_stack_inline): Doom 69.2 G -> 58.6 G host
    cycles; Quake unchanged within noise. Expand-down SS, page crossings and accesses
    past the limit still call C.
  - [x] "dynamic core cache block size" is ignored by dynrec, which always translates
    32 instructions (core_dynrec.cpp CreateCacheBlock call). Not a speed issue.
    Done in c76b94914. Quake: 80 fps at 1, 132-134 at 32, 126-135 at 128 (noise).
  - [x] Writes to pages that hold translated code always call the code page handler
    (mem_write*_seg_drc -> CodePageHandlerDynRec::write*_checked). A real-mode loop that
    writes data next to its own code spends 31% there (dynamic_x86: 38% in its
    CodePageHandler). Done for x86-64 hosts (gen_im_codepage_write): the inline write
    path checks the TLB write handler's vtable, fast_write (blocks present, not ROM) and
    write_map, and stores directly: that loop 2.97 G -> 1.69 G host cycles. Writes over
    translated code, ROM and page crossings still call C. dynamic_x86 has the same cost.

  - [ ] Guest registers live in memory: every instruction loads and stores the guest
    registers it uses (MOV_REG_*_TO_HOST_REG), where dynamic_x86 keeps them in host
    registers for the block (DynReg). This is probably most of the remaining gap
    (Doom about 49 G against 35 G host cycles). A small per-block cache of guest
    registers in host registers on x86-64, flushed before helper calls and exits,
    is the large item left. Not started.
  - [x] String instructions: since 2b8aa8dd2 each MOVS/LODS/STOS first calls
    dynrec_string_slow (a C call even without REP) for the limit check. Inline the
    Segs_fast + limit compare for the common case, or skip the call when the
    segment is a fast expand-up one with limit 0xFFFF in real mode. Measure the
    cost of the call first (Doom/Quake did not change measurably).
    The call cost 24% of a real-mode LODSB/STOSB + short REP MOVSW loop (7.20 G
    host cycles, 5.50 G with the check removed). Done in 38f837f76 (x86-64 hosts):
    gen_string_limit_inline (risc_x64.h) checks Segs_fast and the limit inline for
    no REP and for REP with DF=0 (start + count*size - 1), else calls C as before:
    5.4 G. A real-mode test of 12 limit cases (word at FFFFh, FS: override, a32
    past FFFFh, a32 REP crossing, DF=1, CX=0, wrapping byte/dword runs) gives the
    same faults and SI/DI/CX on normal, dynamic_rec and dynamic_x86; doslib CPU
    tests, the Win95 code/paging test, Doom (54.2 -> 51.4 G) and Quake (131.8 ->
    132.5 fps) unchanged or better.
  - [x] SCAS/CMPS are not translated: each one ends the block and runs in the
    normal core. REPNE SCASB (strlen) and REPE CMPSB (memcmp) are common in C
    runtime code; translate them (C helpers like dynrec_movs*, returning the
    flags) or at least keep the block going after them.
    Done in 7306eef12: dyn_string_compare (decoder_opcodes.h) runs the same limit check as
    MOVS/LODS/STOS (ES only read: Segs_fast bit 1, info bit 9), then
    dynrec_scas_cmps (operators.h), which loops like DoString, sets the CMP lazy
    flags of the last pair (unchanged for CX=0; AcquireFlags before) and returns
    nonzero when the cycles run out with the condition still true (string_break).
    strlen + memcmp loop: 23.2 G -> 15.3 G host cycles. A real-mode test of 16
    cases (REPE/REPNE, CX=0, DF=1, word/dword, a32, FS:, #GP at FFFFh in 16 and
    32-bit addressing, long runs) gives the same SI/DI/CX/flags on normal,
    dynamic_rec and dynamic_x86 at cycles 3000 and max; doslib CPU tests, the
    Win95 code/paging test, Doom and Quake unchanged.
  - [x] Lazy flags, inline now except for rotates, SHLD/SHRD and CF/OF of shift counts other than 1.
    Not inline before (2e86c8e83): PF conditions, CF after INC/DEC,
    ADC/SBB/NEG/shift results. Count which ones remain hot in a profile before
    adding them. PF conditions done in bc5916320.
    ADC/SBB done in 1401baf61: the host redoes them from var1/var2 with CF set from lflags.oldcf (mov
    r8b,[oldcf]; add r8b,0FFh). Edge-value test (ADS8/16/32.COM: 0, 1, max, sign
    boundaries, both carry-ins, all 16 conditions) same on normal, dynamic_x86 and
    dynamic_rec; 16-bit cmp/sbb/jl + add/adc/jc loop (SBL.COM): 3.44 s -> 2.59 s.
    Still in C: CF after INC/DEC, NEG and shift/rotate results.
    SHL/SHR/SAR done in b0c3a46f6: ZF/SF/PF conditions test the stored result (any count); conditions
    with CF or OF need lflags.var2 == 1 at run time and redo the shift by 1 on the host
    (counts 16/24 are stored as 8 for Pentium byte shifts and the 8086 does not mask, so
    other counts are not redone). Found on the way: get_OF for SHR by 1 used var1 > 80h,
    FillFlags >= 80h; get_OF fixed. Edge test (SHS8/16/32.COM: 12 values x counts 1-31 x
    SHL/SHR/SAR, all 16 conditions) same on normal, dynamic_x86 and dynamic_rec on
    pentium and 486; LZG.COM still 0. shr/jc + shl/jnc + sar/js loop (SHB.COM): 2.91 s
    -> 2.22 s. Still in C: CF after INC/DEC, NEG, rotates, SHLD/SHRD.
    NEG and CF after INC/DEC done in 2b6ec90b3: host NEG of var1; INC/DEC load CF from reg_flags
    (mov r8b,[reg_flags]; shr r8b,1, as get_CF) before the host INC/DEC, which keeps it.
    Edge test (IDN8/16/32.COM, 12 values, both carry-ins, all 16 conditions) same on
    normal, dynamic_x86 and dynamic_rec; neg/js + neg/jc + dec/jbe loop (NDB.COM):
    2.77 s -> 1.85 s. Still in C: rotates, SHLD/SHRD, MUL/IMUL, shift CF/OF for counts
    other than 1.
  - [ ] Only POP r/m is left. Inline memory path: the RMW reads (ADC/SBB, RCL/RCR to memory) and POP r/m
    used the C path (790c19347).
    RMW reads done in 4cf93b231: gen_im_tlb_access(rmw) also requires a direct TLB write pointer for
    the page (no fault possible on the write), else the C path with
    dynrec_rmw_unwritable as before. Real-mode test (420 ADC/SBB/RCL/RCR cases, data
    page, across 4 KB, code page) same on normal, dynamic_x86 and dynamic_rec; a
    protected-mode test with CR0.WP and a read-only page (#PF handler makes it
    writable, 144 cases) gives the same results as the build before. ADC/SBB/RCL memory
    loop (ADB.COM): 5.40 s -> 3.92 s user time. POP r/m still uses the C path.
    Found by that test, older than the change: RCL/RCR to memory on a read-only page with
    a count that does nothing (byte 27 = 0 mod 9, word count 32 masked to 0) faults on
    dynamic_rec (the RMW read checks the write) but not on the normal core (no access
    at all). Value and flags match; which one a real CPU does is not checked.
  - [x] Host FPU path (5a55d6bc8): port I/O flushes and reloads the x87 state
    (dh_fpu_load 1.6% of Quake, mostly PIT reads). The I/O handlers never touch the
    guest FPU, so the flush could be limited to helpers that do (FPU exceptions,
    FSAVE/FRSTOR in C).
    Done in 2c975a465: the handlers do use the host x87 (pic_tickindex_t is long double), so the
    FNSAVE stays (FXSAVE+FNINIT+FXRSTOR is slower on Zen 4: 305 vs 250 cycles), but
    dh_fpu_save_io only saves into the FNSAVE image (state_used 2); the next host FPU
    instruction restores it as it is and only a real flush copies it into fpu.*.
    FPU loop with IN AL,40h (FPI.COM, dynrec): 25.4 G -> 23.3 G host cycles.
    Quake timedemo on dynrec 143.8 -> 144.7 fps (within noise).
    The flush at every core return still copies both ways.
  - [x] Host FPU path: FSTP m80 (DB /7), FBSTP (DF /6) and FISTP m64 (DF /7) went to the
    common FPU code (flush + copy, C store, copy + FRSTOR): they have no non-popping form
    for the store, write, pop order that keeps a faulting write exact. Quake (dynrec, 280 s
    run): 122 M of the 125 M flushes with the state in the host FPU came from FSTP m80;
    only 1.6 M from core returns and other C FPU forms.
    Done in 53b5fa97d: gen_im_write_direct_check (one page, direct TLB write pointer: the write
    cannot fault or reach a handler) + gen_im_copy_to_direct; the host FPU stores and pops
    into the buffer, which is copied to the page. Code pages, MMIO, page crossings and
    not-present pages take the C path as before. Loop with an m80 temporary (FPT.COM,
    dynrec): 152.5 G -> 21.7 G host cycles.
    Quake (dynrec, cycles=fixed 100000, 120 s, same 38.6 fps): 128.0 G -> 118.9 G host
    cycles (mean of 4); flushes with the state in the host FPU 125 M -> 3.1 M. At
    cycles=max the timedemo fps did not change (139.9 -> 139.1): the time saved goes
    into Quake's PIT polling, so fps at cycles=max is not a good measure here.
  - [x] SETcc (0F 90-9F, commented out in decoder.h as upstream) and BT/BTS/BTR/BTC/BSF/
    BSR (0F A3/AB/B3/BA/BB/BC/BD) are not translated: each ends the block and the normal
    core runs it (with a host FPU flush on the host FPU path). Quake timedemo run: BT r/m,r
    748 k, SETZ 296 k, BTR 33 k, BTS 4 k, SETLE 2 k.
    Done in 65d599213: SETcc through dyn_branchflag_to_reg (inline form of the block's last
    flag-setting instruction, else the C getter, which now returns 0 or 1: TFLG_P could
    return a flag bit) and AcquireFlags after it. BT/BTS/BTR/BTC Ev,Gv and Ev,Ib call a C
    helper per size and operation (FillFlags + BT_Flags as the normal core, Pentium OF
    included); a register bit number moves the memory offset (dynrec_bt_offset_*, 16-bit
    wrap with 16-bit addressing) before the segment base is added, so the limit check sees
    the word or dword accessed. A generated test of 220 SETcc and 260 BT* cases (all forms,
    negative bit offsets, BP/SS, FS:, 16-bit wrap) and a real-mode limit test (14 cases, 7
    #GP) match the normal core (pentium and 486). BT/BTS/SETcc loop (BTB.COM): 41.8 G ->
    10.4 G host cycles; Quake (dynrec, cycles=fixed 100000, 120 s): 119.5 G -> 114.3 G
    host cycles (mean of 4 alternating runs each). BSF/BSR still go to the normal core
    (not seen in Quake).
    BSF/BSR done in ce811aa44: dyn_bit_scan reads the source first (a fault leaves the flags), then
    a C helper per size and direction (FillFlags, P5_BitScanFlags, ZF as the normal core)
    returns the new destination, the old one for a zero source. Generated test with 160
    BSF/BSR cases (zero/non-zero, register/memory, 16/32-bit) matches the normal core on
    pentium and 486; BSF/BSR loop (BSB.COM): 5.97 s -> 2.44 s user time.
  - [x] The normal core at cycles=max gives another checksum for the generated SETcc/BT
    test (bts/BTS.COM) than at cycles=fixed 50000 (and than dynamic_rec at either), the
    same before the SETcc/BT change; first difference at a SETP right after a near CALL
    returns. Deterministic run to run; a small test of the same sequence does not show it.
    Done in c2be3653f. Cause: the lazy getters disagreed with FillFlags, so the result depended on whether an
    interrupt (FillFlags on entry) came between the flag-setting instruction and the
    condition. get_PF took the parity of the whole 16/32-bit result for ADD/ADC/SUB/AND/
    OR/XOR/SHL/SHR/SAR (since d4462ac2d, 2015; CMP/TEST already used the low byte), and
    get_OF for SHL used MSB(result) XOR MSB(original), FillFlags MSB(result) XOR CF (since
    0ccd0f650, 2018). Both getters now match FillFlags. Test LZG.COM (237 instruction
    forms x 16 operand sets, all 16 conditions read lazily and after PUSHFD/POPFD): 1641
    mismatches -> 0 on normal, dynamic_x86 and dynamic_rec, 386/486/pentium. BTS test now
    gives the same checksum at fixed and max on normal and dynamic_rec, which is also what
    dynamic_x86 (host flags) gave before the fix. Follow-up: gen_branchflag_inline can now
    do P/NP inline (host SETP is the low-byte parity).
    P/NP inline done in bc5916320: LZG.COM 0 mismatches on dynamic_rec 386/486/pentium, BTS test same
    checksum at fixed and max; JP/JNP loop (JPB.COM): 2.42 s -> 1.92 s user time.
  - [x] ARM64 (risc_armv8le.h) has none of the x86-64 inline paths (memory, stack,
    flags, dispatch, code page writes, host FPU does not apply). That is where dynrec
    matters most; needs an ARM64 machine to test.
    Done 2026-12-18 on an Apple Silicon Mac (macOS arm64, --enable-debug build). Doom II
    timedemo demo1 (cputype=pentium, cycles fixed 2000000, "4307 gametics in 363
    realtics" every time), host user+sys time, best of 3:
    | Step | Time |
    |---|---|
    | before | 22.88 s |
    | helpers called with a direct bl, code cache mapped next to the binary (bss reserve, mach_vm_remap) | - |
    | static data through ADRP (+-4 GB) instead of movz/movk | 22.57 s |
    | DRC_INLINE_MEM: memory, segment limit, stack, string limit, code page writes; TLB tables in x23-x26 | 13.46 s |
    | DRC_INLINE_CONDITIONS (byte/word ops in the top bits of a register; PF by folding) | 12.66 s |
    | DRC_INLINE_LAZYFLAGS (&lflags in x27; DualOps no longer passed to the backends) | 12.39 s |
    | DRC_DISPATCH | 10.66 s |
    | linked exits patched into a direct b (DRC_LINK_PATCH, nop until linked) | 10.40 s |
    | cache.block.running stored only on the unlinked exit path | 10.25 s |
    | dispatch entries hold the code page and code address; Clear() drops them (DRC_DISPATCH_FORGET) | 10.0 s |
    | idle skipping of call loops (dyn_idle.h, see Idle loop skipping) | 8.0 s |
    | slow path of a checked access whose limit check passed inline: no second check (DYNREC_SEG_CHECKED); unchained VGA write*_checked without a second virtual call | 7.84 s |
    | INC/DEC dword before a Jcc (MOV/LEA in between allowed, dyn_jcc_soon) inline, CF from the block's previous flag op (gen_incdec_dword_inline) | 7.71 s |
    | Segs_fast bit 2 (SEGS_FAST_FLAT, base 0 and limit FFFFFFFFh): the inline check skips the limit compare | 7.65 s |
    | PageHandler::direct_write (unchained VGA): a write to such a page calls it from the inline path, no helper, TLB lookup or virtual call | 7.47 s |
    cputest (normal vs dynamic_rec, 486 and pentium) gives the README results after every
    step; Windows 3.1 (386 enhanced mode, paging) starts. Tried and dropped: the dispatch
    lookup at each exit instead of the shared stub (0.5% slower, as on x86-64).
    Profiled with an in-process PC sampler (a thread suspending the emulation thread every
    100 us, the code cache dumped at exit): the inline segment limit check costs about 4.5%
    of Doom (measured by leaving it out); a flat 4 GB segment could skip it, but Segs.phys
    and Segs.limit are written in about 100 places that would have to keep a flag current.
    The dispatch lookup at each near RET instead of the shared stub: no change.
    Doom's hot DEC is "dec dword [mem]; mov al,[eax]; mov bl,[ebx]; jnz" after an ADD in the same
    block: get_CF of t_ADDd was 113M calls a timedemo. SEGS_FAST_FLAT needs CPU_SegUpdateFast() after
    every write of Segs.phys/Segs.limit (cpu.cpp, bios.cpp, the debugger adapter; SegSet16 does it);
    a build recomputing Segs_fast at every CPU_Core_Dynrec_Run entry found no stale bit while Windows
    3.1 and 95 start. The unchained VGA writes (Doom) now call
    PageHandler::direct_write from the generated code; the handler's own work (planes, write
    delay, frame tracking) is what is left of them, about 6% of the CPU time.
    Left: DRC_INLINE_FPU_CHECKS (its code is x86 in decoder.h, needs backend functions),
    guest registers in host registers, INC/DEC and ALU ops without a following Jcc still
    call C (dynrec_dec_dword, get_CF in the profile). Translated code is now about 2/3 of
    the Doom profile; Mode X VGA writes (slow path) most of the rest.
    FPU-heavy demos (Eden, 1997, DOS4GW; Explora, 1996, PMODE/W) run unattended with the
    keyboard buffer filled from AUTOEXEC: in Eden, feclearexcept/fetestexcept (FPSR on ARM64,
    which waits for the FP pipeline) were 10% of the samples, about a third of the CPU time
    the emulation used. ClearHostExceptions() only clears when a host flag is set that the
    status word does not record, and FPU_HOST_OP (FADD/FSUB/FSUBR/FMUL/FDIV/FDIVR) skips the
    host flags when PE is already set and the result is finite and normal (the host rounding
    mode is never changed, so overflow always gives infinity). FPSR samples 32.9k -> 0.3k;
    Eden 28.35 -> 27.82 s of CPU in 40 s (it runs in real time; most of it is the rest of
    the emulation). Left in Eden: float80 conversions (convertFrom, convertToIEEE), the
    CheckInputs/CheckInputDenormals/exception checks of each FPU op.
    Dword ADD/SUB/CMP/AND/OR/XOR/TEST whose flags stay live (no Jcc right after) store the lazy
    flags in the call sequence's 5 instructions (gen_lazyflags_call_dword: stp var1/var2, op,
    str res, movz+str type) instead of calling dynrec_add_dword and the like; the flags
    optimization still overwrites the slot. The helpers left the profile (about 1% of the Doom
    samples); the time difference is in the noise. PUSHAD/POPAD (Doom's column drawers, one
    pair per column) access the 32 bytes through one TLB host pointer when the stack is 32-bit
    and they are in one page, instead of 8 CPU_Push32/CPU_Pop32: demo1 7.41 -> 7.31 s.
    Windows 95 and 3.1 start.
    Inline access layout: a flat segment that allows the access (Segs_fast bits 3/4, flat with
    read/write) falls through from one tbz into the TLB access; the limit check comes after the
    fast path and branches back (demo1 7.30 -> 7.07 s). A write to a page without a direct
    pointer (code pages, VGA) branches from a cbz to gen_im_codepage_write after the fast path,
    so a RAM write runs straight through (7.07 -> 7.05 s). PUSH/POP with a flat SS skip the limit
    compare the same way (7.05 -> 6.99 s). demo2 3.41 s, demo3 7.39 s.
    Block exits (cycle check, exception and page fault checks, FPU IRQ check, string breaks) are
    one b.le/cbnz/b.ne to the stub after the block instead of a skip over a b (6.97 -> 6.93 s).
    Critical (1994 demo, real mode, PC speaker playback): its sound interrupt, thousands of times a
    second, rewrites the displacement of "mov bl,es:[disp16]" in its own block; the decoder
    reads modified immediates from the code page but not displacements, so the block was
    translated again after each change: 1.6M translations in 40 s, translation cost more than
    the translated code. DRC_SMC_DISP (ARM64): a modified disp16 ([disp16], mod 2) or 16-bit
    address forms, and a32 [disp32] without base, is read from the code page at run time and left out of the
    write map: 561 translations; host CPU 19.0 -> 7.3 s per 40 s. cputest SMD covers the forms
    (checked to fail with a wrong run-time displacement). Left: disp8 (mod 1) and the
    SIB/base forms of disp32 other than those already read at run time.
    FPU checks on ARM64 (DRC_INLINE_FPU_CHECKS, now backend functions gen_fpu_no_unmasked_exception
    and gen_fpu_no_coprocessor_exception; x86-64 keeps its code there): CR0.EM/TS before and the
    unmasked exception test after each x87 instruction are inline, the IRQ check a load and a
    cbnz, instead of three C calls. Explora 14.42 -> 13.97 s, Eden 26.63 -> 25.15 s (host CPU in
    40 s). Without an x87 long double (ARM64), FLD of a normal or zero float/double and FILD
    word/dword push a host double (use80 false, as the arithmetic results are) instead of
    converting through the 80-bit format, the _EA forms likewise, and FST dword of a double in
    round to nearest uses the host conversion when the result is a finite normal float (or
    zero): Eden 25.42 -> 21.82 s, Explora 14.36 -> 13.91 s. cputest FPC checks the conversions
    (same output before and after; changes when the fast paths are broken).
    FADD/FSUB/FSUBR/FMUL/FDIV/FDIVR skip CheckInputs, the infinity/zero tests and
    CheckInputDenormals when both operands are valid host doubles, finite and not subnormal, the
    memory operand not from a denormal, and the divisor nonzero (fpu_detail::InputsOrdinary):
    Eden 21.5 -> 20.8 s. cputest FPA (special operands, register and memory forms) gives the
    same output before and after. FLD ST(i) of a register held as a double pushes the double
    (it converted to 80 bits and back): Eden 21.1 -> 20.6 s, Explora 13.6 -> 13.25 s; FPA has
    FLD ST(i) cases (valid, full stack, empty register). The fast tests of CheckException and
    StackValid are inline (fpu_helpers.h; RaiseUnmaskedException and StackFault keep the rest)
    and FPOP tests CR0.NE before calling FPU_NumericExceptionPending: Explora 13.14 -> 12.86 s
    (three runs each), Eden unchanged. dynrec reads the operand of FLD/FILD dword and word and
    of the arithmetic forms with a dword float, dword or word integer itself (dyn_read_word,
    the inline TLB read with its own fault handling) and calls FPU_FLD_*_V with the value,
    instead of the FPU function through dyn_pf_safe_call and mem_readd/w: in Eden
    dyn_pf_safe_call 1385 -> 555 samples, mem_readd 1055 -> 338; about 0.5-1.5% (noise level).
    The chained VGA handler (mode 13h) has direct_write functions like the unchained fast one,
    and REP MOVS/STOS take a run of elements in one page to a handler with direct_write through
    it (no TLB lookup and virtual call per element, it cannot fault): Eden 20.6 -> 19.7 s,
    Doom unchanged. cputest VGW (chained VGA writes: REP STOS/MOVS both directions, odd
    offsets, page crossings, MOV stores) is the same on both cores and changes when
    direct_writed is broken. Left in Eden: FXCH, convertToIEEE (FST of 80-bit values), the FPU
    arithmetic itself.
    Tried and dropped: taking segments that were flat when a block was translated as flat for
    the whole block (a test of the Segs_fast bits relied on at the block start, BR_FlatGuard and
    a translation without the assumption when it fails, in-block segment loads forgetting it),
    which removes the Segs_fast load and tbz of each inline access. Doom 6.91 -> 7.0 s: the JIT
    samples did not change (the load is off the critical path on Apple M cores; the samples the
    profile put on it are the address computation before it).
    MUL/IMUL r/m32 and IMUL r32,r/m32(,imm) join the flags optimization
    (InvalidateFlagsPartially, flags types DRC_FT_MULd/IMULd/DIMULd): when an instruction
    setting all flags follows with no flags read between, the call (FillFlagsNoCFOF, CF/OF)
    becomes umull/smull and the stores of EAX/EDX, or mul, in the call slot on ARM64 (a
    flag-free C helper elsewhere). Doom 6.92 -> 6.865 s. cputest MLF (products and CF/OF with
    the flags read and dead) is the same before and after and changes when the patch is broken.
    Tried and dropped: storing 8/16-bit guest registers as a dword (ldr, bfi, str) so that a
    32-bit load of the register after it is forwarded from the store: Eden 20.2 -> 20.3 s, no
    gain (Apple M cores forward the narrow stores).
  - [ ] Windows runs in dynamic_rec now, below. Left: the cost of TLB misses and page faults in a profile.
    Profile with paging on ("dynamic core paging", use_dynamic_core_with_paging):
    the inline memory and stack paths were measured only without paging (Doom,
    Quake), so TLB misses and page fault exits are not measured.
    Found 2026-12-16: dynamic_rec does not run Windows 9x at all by default. With
    "use dynamic core with paging on=auto" it uses paging only while the DOS kernel
    is active (DOS extenders); a booted OS with paging runs in the normal core
    (CPU_Core_Dynrec_Run, by design, see the comment there). Win95 boot profile:
    normal core 66%, translated code 1.3%. Forced to true, Win95 gets to the
    desktop phase and then hangs in nested page faults ("PAGING_NewPageFault() more
    than one level", PageFaultCore/CPU_Core_Full_Run), the same in upstream
    05b0cfa68: dynrec takes page faults recursively, so a fault whose handler
    switches tasks never returns. dynamic_x86 avoids this with non-recursive faults
    (DYN_PAGEFAULT_CHECK around every C call, core_dyn.pagefault, block creation
    retried smaller, exits restarting the instruction). Porting that to dynrec
    would let Win9x use it (the only dynamic core on ARM64 hosts); large change,
    needs every helper that writes guest state before a fault to be restartable.
    Done 2026-12-18 for the ARM64 backend (DRC_PAGING_SAFE, risc_armv8le.h): helpers
    that access guest memory without the _checked functions (stack, PUSHA/POPA,
    ENTER/LEAVE, string ops, far transfers, segment loads, port I/O, x87 loads and
    stores) are called through dyn_pf_safe_call, which runs them with non-recursive
    faults and catches GuestPageFaultException; the block then leaves through a
    page_fault exit (DynRunPageFault) that puts back ESP/EBP/ECX where the instruction
    changed them (DRC_PFR_*) and raises the fault, so the instruction restarts. An
    instruction that runs into a page that cannot be used as code is dropped from the
    block and left to the normal core. Also covers far CALL/JMP Ep and 0F BA with its
    ModR/M byte on the next page. With "use dynamic core with paging on=true" Windows
    95 reaches the desktop (fatal exception 0E during boot before). cputest unchanged,
    Doom 10.25 -> 10.29 s.
    Done 2026-12-20 for x86-64 (risc_x64.h: DRC_PAGING_SAFE,
    gen_create_branch_long_on_byte_nonzero, gen_mov_direct_ptr_keep). Found on the way, on
    ARM64 too: the helpers called with gen_call_function_raw (PUSH/POP, PUSHA/POPA, LEAVE,
    port I/O) and the x87 FST m80/FBSTP/FISTP m64 slow path were not wrapped; far
    CALL/JMP/RET/IRET/INT moved EIP to the instruction start twice when they faulted
    (decode.pf_eip_set); an instruction that ends the block (Jcc, JMP, CALL) and crosses into
    a page that is not present went past the drop check and was translated with a zero
    displacement (Windows 98 hung before Explorer: dyn_closeblock now drops it too). The
    dynrec run loop checks the paging rule for each block (MOV CR0 inside the loop kept
    translated code running) and lets the normal core fallback restart instructions.
    "use dynamic core with paging on=auto" now turns paging on for both dynamic cores the
    first time the guest enables paging and keeps it on (dynamic_x86 flushes its cache
    once); dynrec backends without DRC_PAGING_SAFE (x86-32, ARMv7, ...) still use the normal
    core for a booted guest OS with paging, and take faults recursively under DOSBox-X's
    DOS kernel as before. New test cputest PFSWITCH (pfswitch.asm): the #PF handler switches
    between two ring 3 tasks. Windows 98 + The Sims 90 s on dynamic_rec with auto: 150 ->
    47 s host CPU (it ran in the normal core); dynamic_x86 37 s. Windows 95 and 98 boot on
    both dynamic cores (24 Win98 boots), five CWSDPMI programs run, cputest unchanged.
    The same test found two dynamic_x86 bugs, fixed too: FSTP/FISTP to memory whose write
    faults lost the value it popped since 4fad2fb7f (the inline write reports the fault as
    a db_exception, whose stub did not reload the value), and a faulting FSAVE lost the x87
    state (it has reset the FPU; the stub reloads the image with FRSTOR).
  - [x] The ARM64 build of the changes above runs Windows 10 on the M1 (2026-12-28), and Windows XP and 2000 run in
    dynamic_rec on x86-64. Only a thought: a dropped instruction
    may already have made the flags of the one before it unused (InvalidateFlags patches at
    decode time); the normal core then runs it and sets the flags itself, except for
    shifts by a count of 0 (not seen).

- [x] Idle loop skipping (both dynamic cores, src/cpu/dyn_idle.h): a block
  that only loads, compares and branches back to its own start (Doom's
  "cmp eax,[ticcount]; jne self", BIOS tick waits) ends the time slice at the
  back edge, the way HLT does, unless a read of that pass went to a device
  or an interrupt is pending. Doom timedemo same result, host cycles
  32.7/34.9 G -> 26.5/26.0 G (dynamic_rec), 35.2 G -> 25.9 G (dynamic_x86).
  IDL.COM (cputest) checks interrupt latency: unchanged. 60 demos with GUS/SB
  audio: dynamic_rec 51 identical, the rest vary run to run or differ by a
  sample start a few samples (< 0.1 ms) earlier, which is the slice no
  longer overrunning; dynamic_x86 all within the unchanged build's own
  run-to-run variation (the mixer is paced by the host clock).
  Not covered: loops that span blocks (Doom's I_GetTime call loop, about half
  of its wait), loops that write memory, and dynamic_rec on 32-bit and ARM
  hosts (needs the inline memory reads, DRC_INLINE_MEM).
  2026-12-18: dynamic_rec on ARM64 has DRC_INLINE_MEM now, so idle skipping is on
  there. Also done for dynamic_rec (dyn_idle_scan allow_call): the call loop
  "l: call f; ...; jcc l" where the Jcc goes back to a CALL rel32 right before the
  block and f only loads 32-bit registers from fixed addresses before RET (Doom's
  "call I_GetTime; mov ecx,eax; sub ecx,ebx; jz"). The CALL and f lie outside the
  block, so the skip (dyn_idle_skip_call) checks their bytes again and that f reads
  RAM. Doom timedemo (ARM64, host user+sys): demo1 10.0 -> 8.0 s, demo2 5.9 -> 3.9 s,
  demo3 10.5 -> 8.5 s, results identical; cputest (IDL included) unchanged. No call
  loop was found while Windows 95 boots. dynamic_x86 does not use it.
- [x] 32-bit x86 Linux builds gave Doom timedemo 124 realtics, 64-bit builds
  184, on both dynamic cores with the same sources (found 2026-12-17). The
  delay of a port write overflowed 32 bits above about 700000 cycles and became
  negative (iohandler.cpp, 2026-12-28). Now 220 on both at cycles=1000000.
- [x] 32-bit x86 Linux builds are slow as PIE (Ubuntu's gcc makes one by default): host user time of the Doom
  timedemo at cycles=1000000 (2026-12-28), dynamic_rec 20.5 s, 11.9 s without PIE (64-bit 4.0 s); dynamic_x86
  8.8 s, 8.0 s (64-bit 5.0 s). configure turns it off there now. What is left of the difference in dynamic_rec
  are the inline paths that risc_x86.h does not have (DRC_INLINE_MEM, DRC_INLINE_LAZYFLAGS, DRC_DISPATCH, ...). Not
  planned: core=auto takes dynamic_x86 on x86. Compare builds of the same kind: --enable-debug=heavy turns off the
  dispatch stub, which makes dynamic_x86 slower than dynamic_rec.

## Pentium Pro, MMX and SSE instructions (user, 2026-12-27)

The ARMv8 dynamic core, as dynamic_rec on every host, translates none of CMPXCHG8B, MMX, 3DNow! and SSE to SSE4.2 (nor
CMOVcc, BSWAP, CMPXCHG and XADD until the changes below): each one ends the block and the normal core runs it (illegalopcode
in CreateCacheBlock, core_dynrec/decoder.h). 64-bit code is interpreted by core_long.cpp, its translation
(core_long/dyn.h) needs an x86-64 host. Measured on an Apple M1 before those changes, a loop of 8 integer instructions and
one more, 20 million times, host CPU time (0.12 s of it is the start):

| One more | dynamic_rec | normal |
|---|---|---|
| ADD | 0.39 s | 1.79 s |
| FADD (translated to a call of the C++ code) | 0.53 s | 2.05 s |
| BSWAP, XADD, CMPXCHG | 0.88 to 0.92 s | 1.77 to 1.80 s |
| CMOVcc, PADDD, MOVAPS from memory | 0.97 to 1.00 s | 1.84 to 1.87 s |
| ADDPS | 1.25 s | 2.13 s |

So one such instruction costs about 25 to 45 ns, as much as 15 to 25 translated ones.

- [x] The results are right on ARM: MMX, SSE4, CMOV, FPUSTATE, 3DNOW, P4SYS, K8SYS, I7SYS and the LONG programs of
  src/tools/cputest, 20 pairs of program and cputype on core=normal, dynamic_rec and full, are the same on the M1 as on
  x86-64.
- [x] CMOVcc and BSWAP are translated (dyn_cmov_gvev, dyn_bswap), on ARMv8 with CSEL and REV, on x86-64 with CMOVNZ and
  BSWAP, on other hosts with a jump and a call. The loop above needs 0.40 s with CMOVcc and 0.38 s with BSWAP on the M1,
  as with ADD. Tests: CMOVSEQ (random sequences), CMOV, PFERR.
- [x] dynamic_x86 translates them too (dyn_cmov_gvev, gen_cmov_word, gen_bswap): on a Zen 4 the loop needs 0.16 s, as with
  ADD, before 1.1 s with CMOVcc and 1.0 s with BSWAP. The 32-bit back end uses a jump and MOV, for hosts older than the
  Pentium Pro. Tests as above on 64-bit and 32-bit builds, and Linux 6.18 built for i686 boots and runs a test program.
- [x] CMPXCHG and XADD are translated on both dynamic cores (dynamic_x86 had only the 16-bit and 32-bit CMPXCHG). The loop
  needs 0.40 to 0.44 s with them on the M1, before 0.90 to 1.10 s; with dynamic_x86 on a Zen 4 0.16 to 0.22 s, before 1.1
  to 1.2 s with XADD and the 8-bit CMPXCHG. Tests: CMOVSEQ, NEWOPS (#UD), PFERR, CX8PAGE. CMOVSEQ found that core=full gave
  a wrong result for XADD with the same register twice, fixed.
- [x] dynamic_rec calls the C++ code for MMX, 3DNow! and SSE (dyn_media in core_dynrec/decoder.h, CPU_MediaInsn in
  media_insn.cpp, which includes core_normal/prefix_0f_mmx.h), and the block goes on. The normal core still runs MASKMOVQ,
  FXSAVE, FXRSTOR and instructions with 66h and F2h/F3h together. The loop above, before and now:

  | One more | M1 | Zen 4 |
  |---|---|---|
  | ADD | 0.38 s | 0.22 s |
  | PADDD | 0.95 -> 0.47 s | 0.96 -> 0.36 s |
  | MOVAPS from memory | 0.99 -> 0.47 s | 1.06 -> 0.33 s |
  | MOVAPS to memory | 1.11 -> 0.52 s | 1.19 -> 0.49 s |
  | MULSS | 1.12 -> 0.52 s | 1.26 -> 0.48 s |
  | ADDPS | 1.45 -> 0.82 s | 1.59 -> 0.95 s |

  Tests: MMX, SSE4, 3DNOW, FPUSTATE, PFERR (now with MMX and SSE), MEDIASMC (stores into the running block) and the rest
  of cputest on x86-64, a 32-bit build and the M1; Linux 6.18 (i686) with several processes that use MMX, SSE and x87.
- [x] The same for dynamic_x86 (dyn_media in core_dyn_x86/decoder.h). It still translates MMX to host MMX while the block
  has the FPU registers in the host FPU, on x86-64 hosts now also the instructions that came with SSE (dyn_mmx_sse); the
  rest (CVTPI2PS, PINSRW from memory, PSHUFB mm...) moves the registers to the common FPU and back, about 20 ns. Without
  the host FPU (dynamic_nodhfpu, unmasked x87 exceptions) all MMX goes through CPU_MediaInsn: the host MMX code ran on a
  host FPU that was not set up, and programs hung. The loop on a Zen 4, before and now:

  | One more | dynamic_x86 |
  |---|---|
  | ADD, PADDD | 0.16, 0.18 s |
  | PSHUFW, PAVGB, PMOVMSKB, PINSRW | 1.17 to 1.24 -> 0.18 s |
  | MOVNTQ | 1.30 -> 0.22 s |
  | MOVAPS from memory, to memory | 1.11 -> 0.31 s, 1.38 -> 0.48 s |
  | UCOMISS, CVTTSS2SI | 1.06 -> 0.36 s, 1.18 -> 0.42 s |
  | MULSS, ADDPS | 1.27 -> 0.50 s, 1.82 -> 0.99 s |

  Tests: as above, and MEDIASEQ (random sequences of MMX, SSE, SSE2, x87 and integer instructions).
- [x] x87 stores that change the block they are in (X87SMC). Not only 32-bit builds: FSTP m80, FBSTP and FNSTCW on every
  host, and nearly all x87 stores with the common FPU code (dynamic_nodhfpu, dynamic_rec on ARM and in 32-bit builds) ran
  the old instructions. Clear() of a block sets cache_cleared; after such a store the block tests it and is left.
- [x] Windows with the translated CMOVcc, CMPXCHG, XADD, BSWAP, MMX and SSE code, 2026-12-27, pentium_iii: Windows 98 and
  Windows 2000 on dynamic_x86 and dynamic_rec, with a program that runs integer, x87, MMX, SSE and changing code in four
  threads and compares each result; all as on KVM. The same again after the faster SSE arithmetic (cce765e0c) and, with
  pentium_iii and pentium_4 and more SSE instructions in the program (conversions, RCPPS, RSQRTSS, compares, shuffles),
  after the faster RCPPS to DPPS (02157f2e7). Windows XP SP3 only up to the recovery console of its CD, there was no
  installed XP to test with. Windows 2000 (without ACPI) restarts instead of switching off, on KVM too.
- [x] Faster SSE arithmetic (sse_fp.cpp), 2026-12-27. With rounding to nearest, PE masked and only normal numbers and zeros
  the host does it (functions h_..., vector types of GCC and Clang, so on ARMv8 too); the MXCSR of the host is not touched.
  While PE is clear, h_inexact() finds out whether the result was rounded. Everything else goes to the software as before.
  src/tools/ssefptest compares both ways: 1000 million operations on x86-64 and 600 million on an Apple M1, no difference.
  One instruction on a Zen 4, dynamic_x86, before and now: ADDPS 36 -> 10 ns, MULPS 38 -> 9, DIVPS 41 -> 10, SQRTPS 88 -> 8,
  RSQRTPS 55 -> 18 (a table), MULPD 24 -> 10, MULSS 14 -> 9, CVTTSS2SI 12 -> 8; exact results while PE is clear 17 ns.
- [x] The same in 32-bit x86 builds with GCC, 2026-12-27: the host functions are compiled for SSE2 with a target pragma and
  run if the host CPU has SSE2. There must be no x87 or MMX instruction in them, dynamic_x86 has the registers of the guest
  in the host FPU during the call: check with objdump after changes. One instruction on a Zen 4, dynamic_x86, before and
  now: ADDPS 64 -> 21 ns, DIVPS 88 -> 21, SQRTPS 250 -> 20, MULPD 53 -> 21, MULSS 22 -> 18.
- [x] Windows builds with MinGW (GCC 13 on Linux, SDL2, 32-bit and 64-bit), 2026-12-27, run under Wine: ssefptest (also with
  -march=pentium, as build-mingw-lowend9x) and 14 pairs of program and cputype of cputest on core=normal, dynamic_x86,
  dynamic_nodhfpu, dynamic_rec and full, all as on Linux.
- [ ] Still all in software: 32-bit x86 builds with Clang. Not tested: Visual Studio (one lane at a time there, no vector
  types).
- [x] The common MMX and SSE instructions without exception flags are NEON instructions in dynamic_rec on ARMv8
  (core_dynrec/dyn_media_neon.h), 2026-12-27: moves, logic, shuffles, and integer add, subtract, compare, minimum, maximum,
  average, multiply, pack, unpack and shift by an immediate. The checks (CR0, CR4, MMX state) run once in a block;
  everything unusual goes to CPU_MediaInsn, so the exceptions are as before. x28 holds the address of fpu. One instruction
  in a loop on the M1, before and now (chains where each needs the result before it, except MOVAPS):

  | Instruction | M1 |
  |---|---|
  | ADD, for comparison | 1.7 ns |
  | MOVAPS between registers | 4.8 -> 0.3 ns |
  | MOVAPS from memory, to memory | 8.4 -> 1.1 ns, 9.2 -> 1.1 ns |
  | XORPS, PADDD | 4.6 -> 3.3 ns, 6.2 -> 3.3 ns |
  | PADDD, PXOR with MMX registers | 8.2 -> 3.3 ns |
  | SHUFPS | 5.5 -> 5.2 ns |

  Most of the 3.3 ns is the way of the result through memory (fpu.xmmreg) to the next instruction. Tests on the M1: MMX,
  SSE4, MEDIASEQ and the new MEDIAMOV with several seeds and the rest of cputest; Linux 6.18 (i686) with eight processes that
  use MMX, SSE2 and x87 gives the results of KVM, and that program is about four times as fast as before (2.4 -> 0.6 s).
- [ ] Next for ARMv8, if it is worth it: keep XMM registers in vector registers of the host between the instructions of a
  block; PSHUFB and the other SSSE3/SSE4.1 integer instructions, PMOVMSKB, PEXTRW, PINSRW, PSADBW, shifts by a register.
- [x] sse_fp.cpp: the results are stored with a fixed size (h_store), not with a memcpy of variable length, which was a call
  of the library, 2026-12-27. M1: ADDPS 11.6 -> 10.5 ns, MULPS 11.3 -> 10.1, ADDSS 12.2 -> 10.5, MULSS 12.9 -> 10.9. Zen 4,
  dynamic_x86: ADDPS 10.9 -> 9.7, MULPS 11.8 -> 9.4, ADDSS 11.2 -> 8.1, MULSS 10.0 -> 8.2.
- [x] ADDPS, SUBPS, MULPS, DIVPS, MINPS, MAXPS, SQRTPS, CMPPS and the PD, SS and SD forms are NEON instructions too
  (media_neon_arith), 2026-12-27, if all operands and results are normal numbers or zeros and MXCSR says round to nearest,
  PE masked and already set. The rest goes to the C++ code, which costs about 1 ns more than before. M1: ADDPS, MULPS, ADDSS,
  MULSS 11.3-12.9 -> 3.2 ns, ADDPD 12.2 -> 3.3, MINPS 11.0 -> 4.0, SQRTPS 10.6 -> 0.8, MOVAPS + DIVPS 11.7 -> 1.7, MOVAPS +
  CMPPS 12.0 -> 1.3. Test: MEDIAFP of cputest, the same on normal, dynamic_x86, dynamic_rec (x86-64 and M1), full and KVM.
- [x] The conversions between floats, doubles and 32-bit integers with XMM and general registers, COMISS, UCOMISS, COMISD
  and UCOMISD are NEON instructions too (media_neon_convert), 2026-12-27. NaN, denormals and integers that don't fit go to
  the C++ code. M1, a new result in each instruction, no chain: CVTTSS2SI 9.4 -> 0.7 ns, CVTSI2SS 9.7 -> 0.4, CVTTPS2DQ 12.5
  -> 0.8, CVTDQ2PS 9.7 -> 0.4, CVTPS2PD 10.0 -> 0.8, CVTPD2PS 10.6 -> 1.0, COMISS 6.6 -> 1.4. MEDIAFP tests them with
  numbers near the limits.
- [x] CVTPI2PS, CVTPS2PI, CVTTPS2PI, their PD forms, RCPPS, RCPSS, RSQRTPS and RSQRTSS are NEON instructions too, 2026-12-27.
  The table of f_rcp is computed: x with the middle of its interval as significand, FSQRT, FDIV, rounded to 13 bits; 1/x
  needs the sign of 1 - r*x for one interval (1984 of 2048), where the quotient is just below the middle of two results.
  Compared with f_rcp for all intervals and exponents (776192 numbers). M1, no chain: CVTPI2PS 11.3 -> 0.4 ns, CVTTPS2PI
  12.2 -> 0.9, CVTPI2PD 7.2 -> 0.4, CVTTPD2PI 9.7 -> 0.9, RCPPS 16.5 -> 1.6, RSQRTPS 17.7 -> 1.6.
- [x] Found by the new tests and fixed on all cores, 2026-12-27: CVTPD2PI, CVTTPD2PI and CVTPI2PD xmm, mm did not change to MMX
  state, FNCLEX left SF set (only the dynamic_x86 core that uses the host FPU was right). Checked with KVM: MMXSTATE.
- [x] HADDPS, HSUBPS, ADDSUBPS, ROUNDPS and the PD, SS and SD forms are NEON instructions too, 2026-12-27. M1: MOVAPS + HADDPS
  11.4 -> 1.6 ns, MOVAPS + ADDSUBPS 30.3 -> 1.7, ROUNDPS 67.2 -> 0.5, ROUNDSD 25.9 -> 0.5. Test: MEDIASS3 of cputest, the same
  on normal, dynamic_x86, dynamic_rec (x86-64 and M1), full and KVM.
- [x] ADDSUBPS and ROUNDPS (and PD, SS, SD) in sse_fp.cpp use the host (h_addsub, h_round), 2026-12-27. SSE2 has no ROUNDPS:
  |x| + 2^23 - 2^23, then 1 more or less for the other roundings. Zen 4, dynamic_x86: MOVAPS + ADDSUBPS 40.0 -> 13.2 ns,
  ROUNDPS 75.6 -> 13.5, ROUNDPD 31.7 -> 12.8, ROUNDSS 26.7 -> 12.4. ssefptest and MEDIASS3 have them.
- [x] DPPS and DPPD, 2026-12-27: the elements that are not selected are zero, then MULPS and the sums, with the host in
  sse_fp.cpp (h_dot) and as NEON (media_neon_dot, FADDP). MOVAPS + DPPS: Zen 4 with dynamic_x86 62.4 -> 19.3 ns, M1 54.8 ->
  2.7; DPPD 40.8 -> 18.7 and 41.9 -> 2.5. Tests: ssefptest, MEDIASS3.
- [ ] Programs that clear the exception flags of MXCSR often use the C++ code on ARMv8 until the next inexact result.
- [x] RCPPS, RCPSS, RSQRTPS and RSQRTSS in sse_fp.cpp are computed with the host too (h_rcp), 2026-12-27; f_rcp has the
  special cases. Zen 4, dynamic_x86: RCPPS 16.1 -> 7.1 ns, RSQRTPS 16.9 -> 7.3, RCPSS 11.0 -> 7.1, RSQRTSS 10.7 -> 7.0.
  ssefptest compares all intervals, exponents and signs.

# KVM core (core=kvm) speed

Plan, status and the measurements so far are in KVM-TODO.md (steps 15-26, "Open issues").
The guest itself runs at host speed; the time goes to exits (each 5-12 us of KVM entry and
exit plus DOSBox-X's handling) and to the switches to an emulated core.

- [x] Measure first: benchmark set in `src/tools/kvmbench`, games and Windows 98 boot,
  numbers in KVM-TODO.md step 27 (`perf kvm stat` needs root here). KVM leads on mode
  13h (FastDoom 1691 fps against 342), VESA and Quake (280 against 239 fps), matches the
  dynamic core where step 26 switches (Doom, FastDoom EGA/mode Y), and loses on port
  polling (IOBENCH 9.9 s against 1.6 s) and callbacks (CBBENCH 1.1 s against 0.5 s). A bare
  exit costs 4.1 us on this host. Windows 98 boot: KVM 49 s against 19 s, from the IDE
  `int13fakev86io` round trips; now one stub per sector, KVM 24 s.
- [x] Windows 95 on KVM stops with "Windows protection error" at start-up in about one
  run of four: confirmed as Windows 95's own fast-CPU bug (NDIS.VXD and ESDI_506.PDR delay
  loop calibration divides by the elapsed milliseconds); with longer loops patched in, 12
  of 12 boots worked (KVM-TODO.md open issues). Guests need AMDK6UPD/FIX95CPU.
- [x] Slice timer and slice count: the scanline events ended a slice every scanline;
  `scanline render on demand=auto` now renders on demand with the KVM core (KVM-TODO.md
  step 28). IOBENCH slices 690000 -> 28000 a second, Quake 280 -> 443 fps. (The 1.58
  million `timer_settime` came from running under strace; without it 425000.)
- [x] Emulated time jitter at cycles=max in exit-bound guests: a guest polling 3DAh
  missed 18-30% of the vertical retraces; short KVM_RUNs are now charged at most twice
  their running average, timer-ended ones up to the deadline (KVM-TODO.md step 29). Port
  I/O microbenchmarks about 10% slower, games and Windows 98 unchanged.
- [x] Quake's KVM fps varied 240-440 between runs: the queued write cost estimate froze
  at a random value; now measured once at start-up (KVM-TODO.md step 30). 400-424 fps.
- [x] Quake's KVM fps was still 210-255 instead of 400-435 in 2-4 runs of 10: host load
  (a video playing in a browser); 12 of 12 runs at 408-432 fps on an idle host
  (KVM-TODO.md step 31).
- [x] S3 DirectDraw page flips in Windows 98 on KVM sometimes showed a half-latched start
  address: an exit's port access was done before the overdue display start latch; such
  accesses now wait for the events (KVM-TODO.md step 31).
- [x] The Sims (S3 DirectDraw) on KVM still showed a torn page flip every minute or two: the
  flip's three register writes are microseconds apart in emulated time; the latch now waits
  out a burst of start address writes (KVM-TODO.md step 32). 0 torn in about 15500 flips.
- [x] The Sims' loading screen on KVM still showed frames from a wrong start address: a
  flip's writes up to milliseconds apart there; the latch now takes only complete flips
  (KVM-TODO.md step 33). 0 bad frames in 6314 recorded.
- [x] The Windows 98 test image sometimes did not shut down on KVM (26 of 160 boots with the
  first SHUT.EXE, 2026-12-19): a race in Windows 98, not in the KVM core. The test program
  forces a shutdown from WIN.INI run= while Explorer still starts, and exits at once. KERNEL32
  then faults at BFF80EB6 (mov eax,[edx+0Ch], EDX=0: the module table entry of a process is
  already gone) and its error box waits for a key that no longer arrives. The same fault came
  on dynamic_x86 in 1 of 96 boots with a varying time between ExitWindowsEx() and the exit (0
  of 128 without), and on KVM in 0 of 80 when the program stays alive. A shutdown 1-2.5 s
  later, while Explorer fills the taskbar, can also be lost (KVM 4 of 80, dynamic_x86 1 of
  80). From a settled desktop (15 s later) all 93 KVM boots that got there shut down. Test
  programs should wait for the desktop to settle.
- [x] **Windows 98 on KVM: boots crashed, differently each time** (2026-12-19):
  empty desktop, black screen, triple fault, internal error suberror 3. Host load sets it off
  (8 boots at once plus 32 busy loops on 16 threads: 26 of 40 failed). Cause: cycles=max went
  down to 20000-45000, a few dozen microseconds of guest time per emulated millisecond, and timer
  interrupts nested until the VMM's stack at C0F69000 was full. Fixed with KVM_CyclesFloor():
  at least 200000, or what an idle host can do if the guest exits a lot. Under the same
  load 40 of 40 reach the desktop (one program of the image, Directcd, crashed at the shutdown
  once: not looked into); at normal load
  2 of 240 fail instead of 8, see the next item.
  - Not the cause: core switching (4 of 240 failed with `kvm vga core=off`), counting the time the
    host was away as guest time (20 of 40 failed with only that fixed; fixed anyway).
  - Also fixed, found by reading, no test shows it: interrupts were delivered after STI/MOV SS
    when the slice timer stopped the guest there.
- [x] **Windows 98 on KVM: the desktop stays empty in about 1% of the boots** (2026-12-19): Explorer
  crashes while it starts (C06D007E, SHELL32.DLL not loaded), and the test's typed Enter closed
  its error box. Cause: the Windows 9x TLB bug. VMM's FlushMappedCacheBlock remaps a page
  and copies from it with no INVLPG (https://blog.stuffedcow.net/2015/08/win9x-tlb-invalidation-bug/).
  8 of 1237 such copies took the wrong page, 0 of 1258 with the INVLPG added. With only the
  INVLPG added (scratch build) 0 of 720 boots failed, 6 of 720 without. dynamic_x86: 0 of 240.
  Not tested: an image patched by patcher9x itself. Decision (maintainer): not worked around in DOSBox-X, the
  user patches the disk image with patcher9x; the help text of `core` says so.
- [x] "Fatal exception 0E at 0028:C004E37C in VXD VCACHE(01)" in 24 of 320 Windows 98 boots on KVM with
  a debug build that had an INT3 in VMM's FlushMappedCacheBlock: a mistake in the debug code, not in
  the KVM core. It tested reg_flags before CPU_SyncRegisters(), so with old flags the INT3 went to
  the guest. With the order corrected 0 of 160 failed. KVM_HandleBreakpoint() syncs first.
- [x] KVM core: page table changes (INVLPG, CR3 reload with the same value) made while the guest is
  on the emulated core did not flush the vCPU's TLB when it went back to KVM. KVM does not flush
  it when it gets the same registers again. src/tools/cputest/kvmtlb/run.sh: stale pages in 9 of
  20 runs with `kvm vga core=normal` before, 0 of 20 now; none with the dynamic core, whose cache
  reset probably changes the memory slots. KVM_EnterState() compares PAGING_ClearTLBCount, which also
  replaces the hook for EMS mapping.
- [x] Windows 98's first boot of the unsettled test image (installs hardware and restarts):
  "fatal exception 0E at 015F:BFF72170" (KERNEL32, POP DS). Not a dynamic_x86 bug: the normal
  core fails the same way, 22 of 768 boots, against 20 of 1056 on dynamic_x86 (192 of those
  with the code of before bb4e0edc5). Most likely a race in Windows:
  in the 17 saved states examined a new thread of KERNEL32's first process is at its first instruction,
  its start frame is intact at 50FFB8 in that process's memory context, but the current context
  (VMM's C0015F38) is that of another process with no private memory yet. The page directory
  matches the context VMM has as current, so no page table write was lost. Failures come
  in clusters of boots started together, perhaps from host load (0 of 480 in two other batches).
  Not traced: how Windows gets to start the thread in the wrong context, and so whether
  something all cores share (interrupt timing) makes it more likely than on a real PC.
- [x] Same test, a page fault at 015F:BFF80EB6 (KERNEL32, module file name lookup): not a
  dynamic_x86 bug either, 1 of 768 boots on the normal core, 3 of 1056 on dynamic_x86. Two
  states examined: Explorer looks up its own entry in KERNEL32's module table and the entry
  was empty. Probably Explorer being ended by the test's forced shutdown right after the
  desktop appears, while one of its threads still runs. The 5 boots that hit the 115 s limit
  were probably only slow: none did in 1152 boots with a 160 s limit, where good boots took
  up to 142 s.
- [x] A triple fault whose exception frames hit a stack page that is not present aborted DOSBox-X
  on the dynamic cores (C++ exception thrown through generated code), and a reset out of a
  nested page fault (PAGING_NewPageFault()) left its state behind and hung the guest on all
  emulated cores. CPU_ExceptionCatchReset() catches the reset above the generated code and
  queues it; src/tools/cputest/triple/run.sh. A reset from a page fault handler that
  generated code waits for in a nested loop, without such a catcher, still has to restart
  the DOSBox-X process for a full reset.
- [x] Windows 98 on dynamic_x86 "restarted itself" and ended the run: every run of the
  test image restarts once on every core (Windows finishing its setup at the first boot;
  booted a second time, the image does not), but on dynamic_x86 the queued reset
  (fec15b6ea) still went to the process restart of PR #5718 (RebootLanguage + exit),
  a new process that the test lost. Reset_Decode now resets in-process; Windows 98 boots
  twice and powers off, and a reset test (8042 and port 92h with CMOS shutdown 0Ah, then
  a full reset) passes in one process on normal, dynamic_x86 and dynamic_rec.
- [x] Port I/O reads always exit (5-9 us each; IOBENCH 10.6 s against 1.65 s on the
  dynamic core). The idea was to detect a loop polling a port and advance emulated time to
  the next change of the value. Measured and not done (KVM-TODO.md, open issues): a guest
  that waits for something is not slower for it, and the loops that are slower count reads.
- [x] Callback round trips (about 10 us, CBBENCH 1.4 s against 0.55 s): most is KVM's
  exit and entry, so fewer exits rather than cheaper ones: `CALLBACK_Idle()` in
  DOSBox-X's own wait loops (keyboard, INT 16h, INT 15h waits) could wait in the host
  until the next event instead of a round trip per pass. Done with CALLBACK_IdleUntil(): the disk
  delays, the beep and the printer. 2026-12-30: also INT 16h and PC-98 INT 18h key waits (CALLBACK_HaltFor()),
  INT 15h AH=86h, INT 14h, COM devices, floppy, packet driver, Pause key; a key wait on KVM went from a whole
  host CPU to 5%, test src/tools/waittest. Left as they are: the RTC in INT 1Ah (measured, too short to matter),
  retrace waits, IPX commands and the PC-98 RS-232C BIOS (not measured).
- [x] Keep planar and unchained VGA (16 colours, mode X/Y) in KVM: measured 2026-12-30, not planned. Every access is an exit,
  so the guest runs on the dynamic core meanwhile (step 26), about as fast as with core=dynamic_x86.
  - FastDoom 0.9.1, timedemo demo1, frames per second, dynamic_x86 / KVM: mode Y 325 / 334, EGA 195 / 190, mode 13h 231 / 2199.
  - A window at A0000 with the bytes of one plane could serve plain writes with one plane selected and plane reads. It has
    to change with the map mask: about 20 us with mmap(MAP_FIXED) behind the slot, 160 us with another slot, each including
    the exit of 4 us. A queued write costs 1.5 us (Ryzen 9 7940HS).
  - Accesses in a row without a change of the plane, write mode or bit mask, on average: FastDoom EGA 3236 (4 changes per
    frame, only that would gain much), Doom and FastDoom mode Y 19 to 22 (2900 changes per frame, 72 ms instead of 3 ms),
    Keen 4, Blake Stone and Windows 3.1 (Write) 3 to 4, with about half of the accesses in long runs, Epic Pinball 2, Cosmo,
    Duke Nukem 1, Secret Agent and Prehistorik 2 about 1: they copy through the latches (write mode 1).
  - Most of these games run at a fixed speed anyway. Look at it again if a program is really too slow.
- [x] Switching back from the emulated core resets the whole dynamic code cache. Measured
  (2026-12-28) and left as it is: translating the code again takes at most 0.5% of the time,
  and a game now switches much less (KVM-TODO.md, open issues).
- [x] Voodoo register and LFB writes were MMIO exits each: queued now, and a guest that uses
  the Voodoo heavily runs on the emulated core (KVM-TODO.md step 34). TRIP about 5 -> 120 fps.
- [x] Glide in Windows 9x and the OpenGL Voodoo output on the KVM core: NATURE95 (Vertigo,
  1997) in Windows 98 works with the software and the OpenGL Voodoo (2026-12-19).
- [x] Exit-heavy guests at low fixed cycles on the KVM core (2026-12-30, cbac2edd5): `KVM_Overhead()` charged slow exits and
  gave nothing back for quick ones. They are 2 to 6 times faster now at 3000 and 20000 cycles, see KVM-TODO.md. Guests
  that do nothing but port I/O or DOS calls are still slower than on an emulated core: the exits take the host's time.
  The slice timer at `cycles=max` stays as it is: armed about once in three exits, 0.45 of the 8.8 us of a port read.
- [x] Start-up: the first slot build took about 160-190 ms; done in step 22 (a few ms). A
  whole start and exit takes 0.28 s on KVM, 0.20 s on the other cores (2026-12-19).

# KVM core on Windows (Windows Hypervisor Platform)

- [ ] The same kind of core for Windows (idea of the user, 2026-12-27), with the API that QEMU's whpx accelerator
  uses (WinHvPlatform.dll, `winhvplatform.h`, MinGW has it). An assessment from core_kvm.cpp and the headers, nothing
  is built or measured. Users need a 64-bit Windows with the optional feature "Windows Hypervisor Platform" on.
  - [ ] First a small Windows program that measures the time of an exit (port I/O, device memory) and how exactly
    WHvCancelRunVirtualProcessor() ends a run. That decides if it is worth it. Needs a real Windows PC.
  - Has a counterpart: the VM and its memory, registers, XSAVE state, port I/O, HLT, interrupt window, MSR and exception
    exits, dirty pages (WHvQueryGpaRangeDirtyBitmap), and WHvSuspendPartitionTime() for save states.
  - Device memory: KVM decodes the instruction, Windows only reports the exit. Use the emulated core for it, or
    WinHvEmulation.dll.
  - No counterpart found for coalesced MMIO (the queued video memory writes) and for the shared register page
    (KVM_CAP_SYNC_REGS). Planar VGA modes are probably slower.
  - The end of a time slice is a POSIX timer signal, on Windows it has to be a second thread that cancels the run.
  - core_kvm.cpp has KVM calls throughout: split off what both can use (time accounting, choice of the core, 3DNow!
    and x87 handling) before a second one is written.
  - Load the DLL at run time, so that DOSBox-X still starts without it.

# Normal core (core=normal) speed

Measured 2026-12-16 on x86-64 (Ryzen 9 7940HS), --enable-debug build of main-ai
906fbf178, Doom 1.9 shareware timedemo ("DOOM -nosound -timedemo demo3",
cputype=pentium, cycles=fixed 2000000, same result as the dynamic cores: "2134
gametics in 184 realtics"): 211 G host cycles, 748 G instructions (IPC 3.5),
106 G branches with only 0.09% mispredicted (dynamic_x86: 35.5 G cycles,
dynamic_rec: about 49 G). perf: CPU_Core_Normal_Run_Loop 84% (everything
inlined), Core_SegLimitCheckSlow 4.0%, the EA_32_* functions 5.7%, get_ZF 1.6%.
By source line inside the loop: the opcode switch (core_normal.cpp:199) 23%,
the TLB lookup of mem_readb_inline (paging.h:469/504) 18.5%, Fetchb 10%, the
per-instruction setup at the top of the loop (LOADIP, prefixes, EA table,
DS/SS bases) about 20%. The hottest instructions are the reload of core.cseip
right after LOADIP stored it (14%), the test of the TLB entry for the opcode
fetch (15%) and the reload of core.opcode_index (8%): one serial chain per
instruction (CS base + EIP -> store -> load -> TLB entry -> opcode byte -> jump
table) through memory. Branch prediction is not the problem.

- [x] Instruction fetch: keep a host pointer and linear range for the current
  code page (or the CS:EIP window) and fetch with plain loads, refilling it on a
  page crossing, a CS load, a TLB flush or a mapping change; pages without a host
  pointer (handlers, MMIO) keep the mem_readb_inline path. Writes to the code are
  still seen (the bytes come from guest RAM). Takes the TLB load off the chain,
  about 18% plus most of Fetchb.
  Done in 42695fe19: paging_fetch_page/
  paging_fetch_host (paging.h) hold the read TLB entry of the page last fetched
  from; every paging.cpp function that writes paging.tlb.read invalidates it
  (nothing outside paging.cpp writes it). Doom 209.6 G -> 187.7 G host cycles.
- [ ] Keep core.cseip (and opcode_index/prefixes) in locals for the whole run
  loop instead of the static `core` struct, storing them only where C code needs
  them (exceptions, SAVEIP, callbacks, string ops). The store/reload pairs are the
  two hottest instructions.
  - [x] First opcode byte: fetched from the values just computed at the top of the
    loop (FetchbAt) instead of reloading core.cseip/core.opcode_index; prefixes go
    through restart_opcode as before. Doom 187.7 G -> 158.1 G.
  - Tried: keeping the next linear address in a local (used while reg_eip and the
    CS base are unchanged) to skip the reg_eip reload after SAVEIP: slower (148.3 G
    -> 161.0 G), dropped.
  - Left: every Fetch* still loads and stores core.cseip (the EA_* functions are
    out of line and fetch displacements through it), and SAVEIP/LOADIP go through
    reg_eip each instruction. Breaking that chain needs cseip in a register across
    the EA decoding (EA inline, or passed and returned).
- [ ] Per-instruction setup: last_prefix, opcode_index, prefixes,
  last_ea86_offset, ea_table, BaseDS/BaseSS, base_val_ds/ss and ea_seg are all
  written before every instruction. Reset them only after an instruction that
  had a prefix (or a segment load), from values cached at CS/DS/SS loads.
- [x] Segment limit checks: every memory operand of a segment with
  do_seg_limits calls the out-of-line Core_SegLimitCheckSlow (4%, Doom runs a
  flat 4 GB DOS4GW segment). Precompute per segment register at load time
  whether reads/writes can fault at all (expand-up, limit FFFFFFFF or a 32-bit
  address that cannot exceed it, right type), like Segs_fast of dynrec, and test
  that bit inline.
  Done: Core_SegLimitCheck (seglimit.h, shared with the 286/8086/prefetch cores)
  checks expand-up + inside the limit + CPU_SegTypeFaults inline and calls
  Core_SegLimitCheckSlow otherwise. Doom 158.1 G -> 148.3 G.
  Results of the three changes: Doom 209.6 G -> 148.3 G host cycles (-29%), Quake
  25.8 -> 29.4 fps; doslib 386/286P/286/8086 tests (normal, 286, 8086,
  386_prefetch, 286_prefetch) unchanged; a Win32 test under Win95 (code in fresh
  pages, self-modifying code, code across a page boundary, VirtualAlloc/Free
  churn) gives the same checksums.
- [ ] EA decoding through the EA_32_* function pointer table (5.7%): an inline
  switch for the common ModR/M forms (mod 00/01 with base register, SIB 04h)
  saves the indirect call and the core.ea_seg store. After the fetch cache most
  of EA_32_05_n is its Fetchd; inlining GetEAa at its hundreds of uses would grow
  the loop a lot, so measure code size against the gain.
- [x] Win95 shutdown (ExitWindowsEx(EWX_SHUTDOWN), ~/emu/win95, found 2026-12-16).
  - [x] All cores (and the upstream build) ended in "E_Exit: IRET:Illegal
    descriptor type 0" (or 13): the VMM at 0028:C00013D1 IRETs to the 16-bit
    client's LDT code selector 1BEF, already freed. Fixed in 37510ab94: #GP(selector) as
    the SDM says. dynamic_x86 and dynamic_rec now shut down and power off through
    APM (DOSBox-X exits after 89 s).
  - [x] Intermittent shutdown hang on every core (cycles=max timing): repeated
    runs of the same image shut down and power off in 88-89 s most of the time,
    but normal hung in 1 of 4 and 1 of 5 runs, dynamic_x86 in 1 of 3 (not a
    normal core problem; the earlier "normal never powers off" runs were this
    hang). Samples through the debugger control channel at 200 s:
    - normal: always 00A8:0000CE47 (DOSBox-X's APM 32-bit interface, base F0000)
      with EAX=5305, APM CPU IDLE, ESI changing: Windows idles in a loop.
    - dynamic_x86: a busy loop in 16-bit ring 3 code, CS 0117 (base 9640h)
      EIP 067B-0695.
    - PIC (dynamic_x86 hang): nothing requested or in service, IRQ 3/4/6/7/10/11
      masked, so no stuck interrupt there.
    The two hangs are in different places; not resolved. Real Windows 95 is known
    for shutdown hangs too, so compare with a real machine or another emulator
    before digging further. One 500 s run also logged writes to ROM at C3FFxh
    (lin C129EFFAh..., 20h/07h pairs, a text screen clear through a wrong
    mapping), not seen in any later run; cause unknown.
    Repeated 2026-12-25 with SHUT.EXE (ExitWindowsEx) in WIN.INI run=: the hang comes from shutting
    down while Windows is still starting, not a DOSBox-X bug as far as the tests show.
    - 25 s after the desktop: no shutdown hang in 30 runs on dynamic_x86 (10 of them with the original
      image, which installs new hardware in that boot), 20 on normal, 18 on kvm (2 more kvm runs
      stopped during startup with "Windows protection error", see KVM-TODO.md).
    - at once, dynamic_x86: 6 of 12 runs hang, depending on the load of the host; 3 of 3 with the
      original image. Blue screens, e.g. exception 0D at 1C17:17EB (the code selector is already
      freed) or 0E in VWIN32(01)+441. core=kvm (host CPU) stops with 0D at the same offset 17EB.
    - at once with AUTOTYPE pressing Enter: 7 of 12 hang. Enter closes the blue screen, and Windows
      then powers off or hangs somewhere else (also at 00A8, the APM interface, as above).
    Not compared with a real machine.
  - [x] Windows 98 (2026-12-25): the same kind of hang in the test runs, not a DOSBox-X bug as far as
    the tests show. The runs shut Windows down as soon as the desktop is there, while its startup is
    still running. core=kvm (host CPU) hangs as well. ExitWindowsEx() from a program in WIN.INI run=:
    - at once: 12 of 17 runs hang on kvm; 14 of 15 without the Roxio CD drivers of the image. Page
      fault at IFSMGR(01)+2977 (CR2=0070048D, a freed entry of its list of network resources); the
      blue screen waits for a key behind "It's now safe to turn off your computer".
    - after 25 s: no hang in 20 runs on kvm, 40 on dynamic_x86, 20 on normal.
    `rundll32 shell32.dll,SHExitWindowsEx 5`, used in earlier tests, is wrong: rundll32 passes a
    window handle as the flags and four arguments instead of two. It hangs in 2 of 27 runs even after
    25 s (crash of Rundll32, or an endless wait at "Windows is shutting down").
    Tests should wait and call ExitWindowsEx(). Same result with Windows 95, see above.
- [ ] Lazy flags: get_ZF 1.6%, get_CF/SF/OF smaller. Jcc right after CMP/SUB/TEST
  could test the stored result directly (as dynrec's gen_branchflag_inline does).
  Small here.
- [ ] Not in this profile: x87 (Doom uses none; Quake would show the C FPU, the
  dynamic cores gained most from their host FPU paths; REP MOVS/STOS are done, 37bdca26d),
  and protected-mode Windows workloads (paging, V86). Profile Quake and a Win9x
  workload too.
- Not worth it on this host: computed goto for the opcode dispatch (0.09% branch
  mispredictions).

# Mapper: AUTOTYPE

- [x] Crash at exit in Typer::Callback when DOSBox-X exits during a sequence
  (the mapper freed the key events while the thread pressed one). Fixed in
  ce5a9eada: MAPPER_Shutdown stops the thread first, and its waits end at once
  on exit. "Couldn't find a button named ..." at the end of a run was the same
  cause (the event list was already empty), not a start-up problem: a sequence
  started with -w 0 types correctly (checked 2026-12-14).
- [x] The typing thread called CEvent::Active() from outside the emulation
  thread. Done in b212fe49a: AUTOTYPE runs on PIC events, so -w/-p count emulated
  time. HX-DOS: AUTOTYPE compiles in an --enable-hx-dos build (checked
  2026-12-14 with an i686-w64-mingw32 cross build; include fixes in 25be30068)
  and runs: the mingw-w64 binary loads under DPMILD32 since 409015dcd
  (WaitNamedPipeW) and e57fb4ad3 (condition variables, GetThreadId, volume
  functions via ftruncate64, MSVCRT strtoll/strtoull/_fstat64), run inside the
  Linux DOSBox-X. Test:
  "autotype -w 2 -p 0.3 m d space a b c enter" creates ABC on the mounted
  drive.
- [x] HX-DOS: "SDL windib audio warning: Timeout waiting for audio" about once
  a second, with an audio reset each time. Fixed in 9b29cba88: HX's GetTickCount()
  steps back 1-15 ms while threads run and its waits then time out at once;
  the SDL waveOut wait now counts real time (HX_DOS only). DOSBox-X's PIT
  read-back was checked and is not the cause.
- [x] HX-DOS: sound played about 5% slow and low (440 Hz tone recorded as
  416 Hz): HX's SB16.DLL plays 48000 Hz at about 45454 Hz. Fixed in aa142d3e1:
  mixer rate defaults to 44100 in HX-DOS builds (tone now 441 Hz).
- [ ] HX-DOS: sound inside the Linux DOSBox-X, measured again on 2026-12-28. The dropouts noted here before were mostly
  the recording (SDL_AUDIODRIVER=disk without SDL_DISKAUDIODELAY) and the dynamic core, which is too slow for this nested
  test (a 15 s tone takes 71 s). Use core=kvm outside and DX-CAPTURE /A /-D.
  - [x] HX's clocks were up to 27 ms wrong, and the inner DOSBox-X lost 3% of the time (increaseticks() cuts steps of more
    than 20 ms), so that its mixer ran dry. The cause was the PIT of the outer DOSBox-X: after a read that another thread
    interrupted, it returned the bytes of the count in the wrong order for good. src/tools/pittest.
  - [ ] Run src/tools/pittest/pitlatch.c on a real PC: its expected results come from the data sheet and Linux KVM.
  - [x] Many runs still have about 20 jumps in the waveform a second, from the start to the end, though the mixer does not
    run dry. Not DOSBox-X: HX's SB16.DLL writes one half of its 16 KB buffer (8192 bytes) at every interrupt without
    checking that so much is free. Where it writes depends on how the sound starts: at 6080 while 200 plays is right, at
    1600 while 8400 plays overwrites what is being played, and it stays so. The interrupts come every 46.4 ms, with one
    write each. SDL blocks of 2048 or 4096 samples instead of 2940 do not help: 6 of 8 runs wrote to the half that plays.
    Not tried: starting the sound in another way (waveOutPause(), then waveOutRestart() with both blocks queued).
  - [x] At the exit the last block of sound repeated for up to a second: SDL waited for its last two buffers
    (DIB_WaitDone), HX reports the second one as done only after a second, and its driver plays the 16 KB buffer again
    and again until then. Now waveOutReset() in the HX-DOS version. Not tested on a real DOS PC.
- [ ] HX-DOS, HX side (not DOSBox-X): in a waveOut test program a busy main
  thread halved how often WOM_DONE arrived (178 of 376 buffers in 8 s), and a
  main thread in timed waits on the audio thread crashed in HDPMI (exception
  0Dh in ring 0). DOSBox-X itself played a 13 s tone with two gaps <= 20 ms.
- [x] A save state taken while AUTOTYPE held a key left that key repeating
  after a load. Fixed in d1679bc96: AUTOTYPE is saved with the state ("AutoType"
  component) and goes on typing after a load. States saved before that
  commit in the middle of a key press still come back with the key down; a
  real host key held during a save would too (not AUTOTYPE specific).

# PIIX3/PIIX4 emulation

- Well, now that enough is there for bus mastering, and you have the Intel
  datasheet documenting them, and you have old Pentium systems from the
  mid 1990s with those chipsets on the motherboard, why not flesh this
  emulation out to emulate the whole thing?
- IRQ/DMA routing (which assigned to PCI, which assigned to ISA)


# ACPI emulation

Goal: ACPI that Windows 98, 98 SE, ME, 2000 and XP detect, install and use:
soft power-off, the power button, and PCI interrupt routing. APM stays for
guests that use it.

What is there (Windows 98, 2000 and XP install and run with `acpi=1.0b`):
`acpi=` in [dosbox] (default off), an ACPI table area below FFFF0000h, the
RSD PTR, RSDT, FACS, FACP and a small DSDT made by BuildACPITable() with the
experimental AML writer (ACPIAMLWriter), and the PM1a event/control, PM timer
and SMI_CMD ports at 820h-83Fh. All of it is in `src/ints/bios.cpp`, except
the table memory in `src/hardware/memory.cpp`.

## Power button

- [x] The mapper shortcut `pwrbutton` is the "APM/ACPI power button": a press
  is an ACPI power button event (PWRBTN_STS and the SCI) when the guest has
  enabled ACPI, an APM event otherwise. Checked with
  `src/tools/acpitest` (ACPI) and Windows 98 (APM, suspends).
- [x] Windows 98, 2000 and XP installed with ACPI shut down and power off by
  it (2026-12-22). With the power button set to standby in the power options,
  a press puts them in S1 and the next one wakes them, twice in a row, KVM and
  dynamic_x86; shutdown from the Start menu still powers off afterwards.
  If a key is pressed while XP is still waking, its welcome screen may ignore
  the keyboard until a mouse click: XP reads the keys, the screen has no focus.

## Known problems in the current code

Fixed 2026-12-22, checked with `src/tools/acpitest` on the normal, dynamic_x86,
dynamic_rec and KVM cores, and iasl/acpiexec: Device (PCI0) was not closed,
resource template checksums were wrong, no \_S5 and no power-off, the SCI was
never released, TMR_STS came half as often as it should, no byte accesses to
the PM1 registers, and the PM timer returned more than 24 bits.

- [x] The SCI shares its IRQ with PCI devices: a line state per source in the
  PIC (`PIC_SetIRQLine()`, pic.h).
- [x] GBL_RLS is only logged and GBL_STS is never set: not needed (checked 2026-12-28). They are for the side that waits
  for the global lock, and this BIOS never takes it or waits for it; no field in the DSDT uses it. The lock itself is in the
  FACS, where the guest can take and release it. Linux 6.18 and the Setup of Windows XP SP3, Vista and 7 (KVM, start only)
  enable the event (GBL_EN) and never write GBL_RLS. It would be needed for hardware that the BIOS and the guest share
  through the lock, such as an embedded controller.
- [x] INT 15h E820h reports the ACPI region. All of it is type 4 (NVS), also
  the tables: they are in memory of their own, not in RAM that the guest
  could reclaim.
- [x] The GPE0 block (82Ch) has events for the keyboard (3) and the mouse (4) as
  wake-up devices. It must exist in any case: ACPI.SYS of Windows 98 allocates
  0 bytes for its event table without one and crashes in the VMM.
- [x] `acpi rsd ptr location`, `acpi sci irq`, `acpi iobase` and `acpi
  reserved size` were never read, 2026-12-27. Checked with
  `src/tools/acpitest/acpitest.py` (normal, dynamic_x86, dynamic_rec, KVM) and
  Linux. The states have the I/O base at the end, states of older versions
  are taken as 820h. A Windows 98 installed without ACPI starts with them.
  Not tested: Windows installed with ACPI (needs a new installation). The
  Windows 2000 in ~/emu/win2k_vm was installed without ACPI and stops with
  7Bh when it is on, whatever the settings and also with `bios
  date=01/01/92` (the same before this change). With `acpi=off` it starts.
- [x] The debug port (`ACPI_DEBUG_IO`, 840h, `\DBGV` in the DSDT) was not
  connected, 2026-12-27. AML code can write numbers of 32 bits to the log with
  it (`misc=debug` in [log]). Checked by `acpitest.py`.
- [x] A state of DOSBox-X's own DOS loads after another system was booted (2026-12-27): load() asks its questions, resets
  the machine, and the first shell loads the state at its prompt instead of running AUTOEXEC.BAT (`after_reset` in
  savestates.cpp). That needs the callbacks and DOS_GetMemory() blocks of the new DOS where a fresh start has them:
  compared for svga_s3, cga, tandy and EMM386, and with IPX, NE2000 and GUS. Test: `savestatetest.py --what dB 8B`,
  also with `--pc98`. A guest that only jumps to FFFF:0000 brings DOS back without VM_EVENT_RESET; IPX had no interrupt
  handler then (fixed 2026-12-27, `ipxtest.py --restart jump`).
- [x] Save states contain the ACPI registers, the PM timer event and the table
  memory (`ACPITEST S` in `src/tools/acpitest`, normal, dynamic_x86,
  dynamic_rec and KVM cores).
- [x] Save states contain the IDE controllers, hard disks, CD-ROM drives and the
  PCI bus master, with the command in progress and their events (component
  "IDE"). Checked with Windows XP: saved while it copies files, loaded in
  another session, the copies compared; and with a DOS program that checks
  every sector it reads and writes by bus master DMA and READ/WRITE MULTIPLE.
  The CD-ROM drive the same way, saved while a DOS program reads sectors by PIO
  and DMA (normal, dynamic_x86 and KVM cores).
  The contents of the disk image are not in a save state: it has to be the
  image as it was when the state was saved.
- [x] Save states: the PCI configuration space of the other devices (component
  "PCI": the writable bits, for the same device in the same slot) and the time
  stamp counter as of the moment of saving, also the KVM vCPU's. Test:
  src/tools/pcistate/pcistate.py (from each core to each core). For the Voodoo
  only its window is restored: the state of the chip is not in save states.

- [x] Windows XP and 2000 crashed or stood still after their state was loaded in a new session, 2026-12-25. Two
  causes: the disk image was opened again as a FAT drive, which fails with NTFS, and the guest had no disk; and the
  S3's linear framebuffer and registers were not mapped until the guest wrote to CR58-CR5A. Test:
  src/tools/statedisk. Windows XP on kvm, dynamic_x86 and dynamic_rec, chkdsk after loading finds no
  errors. Windows 2000 was not tested again. A state only fits the disk image as it was when saved: DOSBox-X asks
  before loading if the image was changed after that or is missing (entry "Disk_Images" of the state: time of the last
  write, and a write counter for the same session). Only hard disk images; for floppies and VHD parents it does not
  look. Open:
  - Drive letters in DOS (Drives[]) whose image file is gone are dropped with a message in the log. Until 2026-12-28 that
    crashed: the data of the drive in the state was not skipped, and the rest was read from the wrong place. Test:
    src/tools/savestatetest/drivegone.py.
  - [x] A state saved during a ViRGE image transfer lost the rest of the transfer, fixed on 2026-12-28. Test:
    src/tools/savestatetest/virgexfer.py.

## ACPI version (`acpi=`)

The setting decides which version of the specification is emulated, so
everything the guest can see has to follow it (ACPI_version, 100h = 1.0,
10Bh = 1.0b, 200h to 20Ch = 2.0 to 2.0c, 300h to 30Bh = 3.0 to 3.0b,
400h and 40Ah = 4.0 and 4.0a, 500h, 50Ah and 600h = 5.0, 5.0a and 6.0). 1.0 and 1.0b differ only in the log so
far, and so do 2.0 to 2.0c.

Reference: `apis/acpi` in the decomp-doc repository, compiled from every
edition from 1.0 to 6.6. Its "Since" columns say which edition added each
table, field, flag, object and AML opcode.

- [x] 1.0 and 1.0b.
- [x] 2.0 to 2.0c (2026-12-23): RSD PTR revision 2, XSDT, FACP revision 3 with the
  X_ fields, PM profile, boot flags and the reset register (port 834h, value 1),
  FACS version 1, DSDT revision 2.
- [x] 3.0 to 3.0b (2026-12-29): FACP of the XSDT revision 4, MADT revision 2, and from
  3.0a on the flag "MSI Not Supported" (Linux turns them off then) unless there is the
  SATA controller, the only emulated device with message signaled interrupts. The flag USE_PLATFORM_CLOCK is left clear:
  it would keep Windows from using the time stamp counter, its fastest clock. The new
  objects are optional or for things that are not emulated (thermal zones, batteries,
  PCI Express). The tables that Windows 98 to XP read are the same as with 2.0c, byte
  by byte, without an APIC; with one only the revision of the MADT differs.
  Tested: src/tools/acpitest on normal, both dynamic cores and KVM; Linux 6.18 (3.0
  and 3.0b on KVM, 3.0a on dynamic_x86) without ACPI errors, powers off; Windows 10
  (3.0b, HPET, KVM) starts, and powers off; Windows 7 Setup (3.0b, KVM) up to its first page.
- [x] 4.0 and 4.0a (2026-12-29): MADT revision 3 and FACS version 2, the FACP is the one
  of 3.0b. The flag 64BIT_WAKE_SUPPORTED_F is clear: there is no sleep state that wakes
  through the waking vector. The new tables and objects (hardware errors, power meters,
  fans, batteries, wake alarm) are optional and for things that are not emulated.
  Windows 98 to XP see the new version of the FACS, nothing else is new for them
  without an APIC; not tested with 4.0. Tested as 3.0 above: ACPITEST, Linux (4.0 on
  KVM, 4.0a on dynamic_x86), Windows 10 and the first page of Windows 7 Setup (4.0a).
- [x] 5.0, 5.0a and 6.0 (2026-12-29): FACP revision 5 with 268 bytes, or 6 with 276. The
  new fields are zero: the sleep registers are for machines without the PM1 registers,
  the hypervisor name is for hypervisors. MADT and FACS as in 4.0.
- [x] The access size in the register descriptions (GAS) of the FACP was 0, undefined. It
  is set from 3.0 on, 2.0 has no such field. With a FACP of revision 5 or later the HAL
  of Windows 10 takes 0 as byte access, too small for PM1 (hal.dll 22H2, C0000001h). It
  then never sets up the 8259, whose timer interrupt arrives as vector 8: bug check 7Fh,
  a "double fault", in an endless loop at the logo (4 of 4 starts). Windows 7 Setup and
  Linux do not mind.
  Tested with that: ACPITEST on normal, both dynamic cores and KVM; Linux 3.0b, 5.0 and
  6.0 (KVM), 5.0a (dynamic_x86); Windows 10 with 4.0a, 5.0 and 6.0 (KVM, HPET) starts
  and powers off; first page of Windows 7 Setup with 6.0. On KVM with cputype=opteron,
  2026-12-29: Setup from the CD up to its first page, Windows 8 with 5.0 and 6.0, 8.1
  with 6.0, and XP SP3 with 6.0 (it uses the APIC: all of the 8259 is masked, not with
  acpi=off). Not tested: Windows 11, 98 and 2000 with 3.0 and later, and complete
  installations other than Windows 10.
- With 2.0 there are two FACPs: the RSDT has the one of ACPI 1.0 (116 bytes), the
  XSDT the one of 2.0 (244 bytes). Keep that for later versions. The HAL of Windows
  2000 copies the FACP of the RSDT with the length in its header into a global of
  132 bytes; behind it are pointers that it frees when it wakes from S1 (STOP 1Eh
  in ExFreePool, every time with the long FACP). 32-bit Windows XP reads only the
  RSDT too: its NTLDR never sets its XSDT pointer. So Windows 98 to XP see the
  tables of 1.0 apart from the DSDT revision and the FACS version; Linux uses the
  XSDT. XP also ran with the 2.0 FACP in the RSDT, and 2000 and XP restarted with
  the reset register then.
- The word and dword address space descriptors have a length field in every
  version. The layout in the text of 1.0 has none, but its size for the word
  descriptor (13) includes it. Without it Windows 2000 and XP stop with A5h.
- [x] Table layouts per version:

  | `acpi=`      | RSDP revision | Root tables | FADT revision, length |
  |--------------|---------------|-------------|-----------------------|
  | 1.0, 1.0b    | 0 (20 bytes)  | RSDT        | 1, 116                |
  | 2.0 to 2.0c  | 2 (36 bytes)  | RSDT + XSDT | 3, 244                |
  | 3.0 to 3.0b  | 2             | RSDT + XSDT | 4, 244                |
  | 4.0, 4.0a    | 2             | RSDT + XSDT | 4, 244                |
  | 5.0, 5.0a    | 2             | RSDT + XSDT | 5, 268                |
  | 6.0          | 2             | RSDT + XSDT | 6.0, 276              |

- [x] FADT flags and fields only from the version that added them: DCK_CAP
  1.0b, the reset register and the 64-bit X_ fields 2.0, and so on.
- [x] AML: the writer must not emit opcodes that the selected version does not
  have (the opcode enums in bios.cpp already note the version). DSDT revision
  1 means 32-bit integers, 2 means 64-bit ones (2.0). Checked on 2026-12-29 with
  a parser of our own: the DSDTs of all 14 versions, each without PCI, with the
  defaults and with many PCI cards, HPET, APIC and PIIX4. All opcodes, predefined
  names and resource types are of ACPI 1.0, and only the header differs between the
  versions. The writer has no functions for newer opcodes: one that is added has to
  look at ACPI_version.
- PCI0 has both _HID and _ADR, of which ACPI 6.6 allows only one. Left as it is:
  Windows 98 to 10 and Linux work with it.
- [x] Methods: \_OSI is new in 3.0, guests before it are told apart by \_OS. The
  guest provides both, and the DSDT calls neither.
- [x] Test with more than one version (2026-12-23), each guest with the same
  installation, made with `acpi=1.0b`. `acpi=1.0`, `1.0b`, `2.0` and `2.0c`: Windows
  98, 2000 and XP start and power off by the power button (KVM). `1.0` (KVM) and
  `2.0` (KVM and dynamic_x86): also standby (S1) and waking. `2.0`: restart (KVM),
  Device Manager of 2000 and XP without problems.
  Tiny Core Linux 15 (32 bits, kernel 6.6): `1.0b`, `2.0`, `2.0c` on KVM, `2.0` on
  dynamic_x86 and normal: no ACPI errors, power-off, and with 2.0 it restarts by the
  reset register. `ACPITEST` for all six versions, normal, dynamic_x86, KVM.
  New installations of Windows 98 (`setup /p j`) and XP with `2.0`, KVM and
  dynamic_x86: they use ACPI, Device Manager without problems, standby (S1) and
  waking, restart and the power button work.
  Not tested: a new installation of Windows 2000 with 2.0.

## Windows 98 to Windows XP

- [x] Check the tables outside the guest first: dump them and decompile them
  with iasl (ACPICA), and look at them with a Linux guest, which logs AML
  errors.
- [x] DSDT: describe the machine that is emulated. PCI0 with its bus number,
  I/O and memory windows in _CRS; the ISA bridge and the motherboard devices
  (PIC, DMA, PIT, RTC, keyboard, mouse, FPU, COM, LPT, floppy) with the
  resources of the current settings; the reserved ports of the ACPI
  registers; \_PR processor object.
- [x] PCI interrupt routing: _PRT with one link device for each IRQ in use.
- [x] The link devices are fixed to the IRQ of dosbox.conf. Real ones
  (_PRS/_SRS/_DIS on the PIRQ registers) are not needed, no more than the PIRQ
  registers themselves (see "The PIRQ registers of the bridge").
- Not planned (user, 2026-12-29): the registers where the chipset has them when
  PIIX4 is emulated, with the power management function (8086:7113) and its PMBASE
  register. No guest is known to need it: Windows and Linux take the addresses from
  the FACP, and in Linux 6.18 only a quirk (reserves the ports) and the SMBus
  driver look for that function.
- [x] No duplicate devices: the PnP BIOS reports the same motherboard devices
  as the DSDT, but Windows 98, 2000 and XP list each of them once.
- [x] How each version decides to use ACPI: Windows 98 setup needs
  `setup /p j`. Windows 2000/XP setup want a BIOS date of 01/01/1999 or later
  (ACPIBiosDate in TXTSETUP.SIF) or a BIOS in their list, so the BIOS date is
  12/31/99 instead of 01/01/92 while ACPI is on.
- [x] S1 (standby): `ACPITEST B` on the normal, dynamic_x86, dynamic_rec and KVM
  cores, Windows XP (KVM and dynamic_x86; its S3 driver needs VBE/PM, INT 10h
  AX=4F10h) and Windows 2000 (KVM). Also saved in standby and loaded in another
  session.
  Normal core: both boot, sleep, wake by the power button and power off.
- [x] Windows 2000 wakes by a key only when "Allow this device to bring the
  computer out of standby" is checked for the keyboard in Device Manager (off
  by default). XP wakes by a mouse click. The screen can stay dark until the
  next key or click.
- [x] S1 in Windows 98 (first edition), KVM and dynamic_x86: "Stand by" in the
  Shut Down dialog; a key, a mouse click (not a movement) and the power button
  wake it, a key without any setting in Device Manager. Sleeps a second time,
  powers off afterwards. Also saved in standby and loaded in another session.
- [ ] Possibly S3 (needs the FACS waking vector) and the RTC alarm. S4
  (hibernate) of Windows 2000/XP only needs a working power-off.
- [x] Windows 98 (first edition): new installation with `setup /p j`, Device
  Manager without conflicts, shutdown, power button; KVM and dynamic_x86.
- [x] Windows XP (new installation) and Windows 2000 (upgrade from Windows 98,
  the CD at hand is an upgrade edition), installed on KVM with
  `cputype=pentium_ii`: both choose the ACPI HAL, Device Manager without
  conflicts, ES1371 on IRQ 11, power button. Both also boot, play sound on the
  ES1371 and shut down from the Start menu on dynamic_x86.
- [x] Windows XP installed with `acpi=off` stops with 7Bh when booted with
  `acpi=1.0b`. The reason is the BIOS date, not ACPI: with 01/01/92 XP ignores
  the PCI bus and finds the disk by the PnP BIOS (PNP0600); with a newer date
  (12/31/92 is enough, also with `acpi=off`) it finds the PCI bus and no
  longer the disk. With `bios date=01/01/92` (or `enable pci bus=false`) it
  boots with ACPI on (KVM and dynamic_x86) and works as with `acpi=off`: "safe
  to turn off" at shutdown, the power button does nothing. XP installed with
  ACPI hangs at a black screen with `acpi=off`.
- [x] With `acpi=off`, XP does not see the PCI bus because of the date
  01/01/92 (ES1371 and other PCI cards not found). With `bios date=12/31/99`
  its setup sees the bus, but finds the devices of the PnP BIOS (IDE, keyboard)
  only behind a PCI to ISA bridge: `pci isa bridge=piix3|piix4` (configuration
  space only, PCI device 6). Installed that way (KVM): PIIX4, and PIIX3 with
  `pci bus master=piix3`; S3 and ES1371 found. Also installed
  with ACPI and PIIX4, where the ISA bus in the DSDT has the address of the
  bridge: sound, power button. An XP or 2000 that was installed without the
  bridge stops with 7Bh when it is added. Windows 98 installs both bridges.
- [x] The PIRQ registers of the bridge have no effect, there is no $PIR table
  (INT 1Ah AX=B10Eh): not needed. Each PCI card has the IRQ of dosbox.conf in
  its interrupt line register, as if the BIOS had routed it. Windows 2000 and
  XP take it from there (ES1371), and Linux 6.18 without ACPI too: its RTL8139
  driver gets its interrupts on IRQ 10 and 11, with and without the PIIX4
  bridge (KVM, dynamic_x86, 2026-12-28).
- [x] PCI BIOS: the protected mode entry point that INT 1Ah AX=B101h returns in
  EDI did nothing, and each 32-bit caller got a triple fault (IRETD for 16-bit
  code instead of RETF). It works since 2026-12-28, with the functions of INT
  1Ah. `pci bios protected mode entry point=false` turns it off. No guest that
  uses it is known. Test: src/tools/pcibios. There is no BIOS32 directory: Linux
  would use it instead of the direct access to the bus, which works.
- [ ] When the Pentium MMX laptop is connected again (user, 2026-12-28): see if
  the PCI BIOS entry point works there as expected, if its BIOS has one. Run
  PCIBIOS.COM of src/tools/pcibios without W (that would write to a PCI device)
  and without EMM386. It says if there is none. R and P lines should be the
  same, with 0 at the end of P.
- [x] Windows 2000 with `acpi=off` (upgrade from Windows 98 without ACPI, KVM,
  HAL "Standard PC") is like XP: with the date 01/01/92 no PCI bus and no
  ES1371; with `bios date=12/31/99` setup stops with 7Bh, with
  `pci isa bridge=piix4` too it installs and finds S3 and ES1371. "Safe to turn
  off" at shutdown, the power button does nothing, no APM tab in the power
  options. The floppy controller has code 10 unless `[fdc, primary]` has
  `enable=true`.
- [x] ES1371 in Windows 2000 and XP without ACPI: the driver's interrupts were
  lost, because the interrupt controller only knew edge triggered ones (the
  earlier note that it plays was wrong, only the loudness was checked). With
  the ELCR and level triggered interrupts a wave file is recorded as it is in
  the file (correlation 0.998), with and without ACPI, KVM and dynamic_x86
  (Windows 2000). Test: `src/tools/elcrtest`, `src/tools/pcistate`. To record
  with SDL's disk driver set SDL_DISKAUDIODELAY=21, or it runs at 14% speed.
- [x] XP with ACPI on `dynamic_x86` stopped at some starts with 7Eh in Mup.sys:
  a REP MOVSD of ndis.sys at FC3B0011h, interrupted at the end of a time slice,
  went on at FC3A0011h. The exit code of a block added to EIP with the operand
  size of the block's last opcode and lost the carry after a 66h prefix; same in
  dynamic_rec. 0 of 30 starts since, 5 of 36 before. Test:
  `src/tools/cputest/eipcarry.asm`.
- [x] Windows 2000 and XP: keys pressed while Windows starts left the keyboard
  (and the PS/2 mouse) dead for the session. i8042prt.sys reads the 8042 command
  byte (64h/20h); a waiting scan code was put over the unread answer, the driver
  took it for the command byte and wrote it back with IRQ 1 off. Now a byte in
  the output buffer stays until port 60h is read (only an answer still replaces
  an unread scan code). Tested with a key every second during startup: 2000, XP,
  98. Test: `src/tools/kbdtest`.
- [x] Windows 2000 sometimes took about 3 minutes to start: the load of the host
  (other jobs, load 20-30 on 16 cores), not the emulation. To the logon on a
  quiet host: KVM 57-60 s, dynamic_x86 72 s; the same after a killed session;
  more than 95 s when it shares its host CPU with two other processes. "IDE
  abort dh=0xa0 with error on 0x1f0" in the log is command DEh (Media Lock),
  twice at every start; a fixed disk rejects it. Most of a quiet start is
  waiting (KVM: 17-21 s of CPU time): 13 s for the seeks and the rotation of the
  emulated disk (`hard disk instant mode=true`: 48 s, dynamic_x86 51 s), 20-25 s
  in pauses of 0.1 to 4 s without a disk command.
- [ ] ACPI versions, not tested yet: complete installations with 3.0 and later other than Windows 10, Windows 98 and 2000
  with 3.0 and later, Windows 11. Done, see above: Windows 98, 2000 and XP with 1.0b, 2000 and XP with `acpi=off`,
  64-bit Vista with 2.0c, Windows 10 with 2.0 and 4.0a to 6.0 (KVM, partly dynamic_x86).
- [x] The "very experimental" warning is gone from the `acpi` help text,
  2026-12-29. The default stays `off`.


# S3 emulation

- Add a dosbox.conf setting for the S3 memory clock (MCLK, SR10/SR11), next
  to `vmemsize` in [dosbox], for example `s3 mclk = auto` with a value in MHz
  (or raw SR10/SR11 PLL values). `auto` (the default) keeps the current
  per-card values in SVGA_Setup_S3Trio (`src/hardware/vga_s3.cpp`): 40MHz
  (43h/36h) on the ViRGE, 45MHz (datasheet power-on value) on the ViRGE/VX.
  Other values would let users emulate a card with a different MCLK, which
  changes what the S3 Windows drivers do: the Windows 3.1 DCI library
  (RFMK2V.DLL) and the Windows 98 S3V.DRV look up the minimum YUV overlay
  stretch in their 5631_*.INI tables by MCLK (e.g. 800x600 64K colors at
  60Hz: 1.0x at 40MHz, 1.5x at 50MHz), and S3V.DRV offers no DirectDraw
  overlay at all outside 30-70MHz. The table rows also depend on the memory
  type (CR36 bits 3-2) and memory size, so it may make sense to allow the
  memory type to be set too. Convert MHz to the nearest M/N/R with
  MCLK = (M + 2) * 14.318MHz / ((N + 2) * 2^R), preferring the S3 BIOS
  values the drivers recognize (40h/1Ah and 41h/28h = 50MHz, 43h/36h =
  40MHz, 42h/41h = 60MHz).

# Tseng ET4000 emulation

- Write a DOS program that dumps the ET4000 board's translation ROM, to run on
  a real ET4000 board that has one. Without the ROM, the 6845 compatibility
  mode (CRTC 34h bit 7) and the EGA translation (CRTC 34h bit 5, Tseng TVDIAG
  "Set EGA mode") are approximated with the VGA rates (`ET4K_6845GetTiming` in
  `src/hardware/vga_tseng.cpp`); the dump would let the emulation translate
  the CRTC and Misc Output values the way the board does. ET4000 data book
  section 2.2.5: two 32KB ROMs (write and read), addressed by BDB(14:8) (CRTC
  34h bit 7 complemented, Misc Output bit 2, CRTC index 0-1Fh; index 1Ah for
  Misc Output) and the 8-bit value; BDB(15) is TS7 bit 7. Write ROM: write
  each value with CRTC 34h bit 5 set (KEY unlocked), read it back with bits
  4-5 clear. Read ROM: write the raw value with translation off, read it with
  bit 4 set. Run all combinations of TS7 bit 7, CRTC 34h bit 7, Misc Output
  bit 2 and EMCK (CRTC 34h bit 0, which selects the map in 6845 mode). Save
  and restore the whole video state, and blank the screen while dumping, since
  arbitrary timing values reach the CRTC. A board without a translation ROM
  should read back the bus value or FFh, so the program should report which
  one it found.

# PC-98 PEGC video memory tests

The PEGC 256-color plane mode (E0100h bit 0 = 1, `vga_memory.cpp`) was written
from the satotomi and "PC-9821 Graphic function" documents and checked with
Windows 3.1's PEGCV8.DRV and small test programs in DOSBox-X only. Test
programs that run on a real PC-9821 with the PEGC (and print or save what they
read back) would settle these points; then run them under DOSBox-X and fix
what differs.

- 2-screen mode (port 6Ah 68h): plane window offsets 7D00h-7FFFh, past the
  400 rows of a page. Do they reach the 6KB gap between the 256000-byte page
  and the next 256KB, or wrap? Does B0000h-B7FFFh mirror A8000h-AFFFFh in
  plane mode (DOSBox-X mirrors it)?
- Packed bank windows (E0004h/E0006h) in 2-screen mode: are the banks
  absolute in the 512KB, as DOSBox-X does, or relative to the A6h page?
- Plane reads with E010Ah bit 0 clear (documented as undefined): what is
  returned? DOSBox-X returns plane 0.
- The shifter: a write is done only once the shifter holds the rest of the
  access (Neko Project II's EGC rule, which PEGCV8.DRV needs for the menu
  checkmark). Check the last write of a blit when the source is used up with
  fewer pixels than an access, in both directions, with byte, word and dword
  accesses, and a read shift larger and smaller than the write shift.
- Dword and unaligned accesses in plane mode (DOSBox-X splits unaligned ones
  into smaller aligned accesses), and descending mode (E0108h bit 9) with
  dword accesses.
- Reads that load the pattern register (E0108h bit 13) and the two pattern
  register layouts (bit 15); reading E0120h onward back in both layouts.
- The access plane mask E0104h together with the ROP and the compare reads.
- Mixing plane writes with the linear framebuffer (F00000h and the
  high alias) and with packed bank accesses in one program.
- 16-color mode after the PEGC changes: a regression run of the EGC
  (EGCN4.DRV in Windows 3.1, EGC test programs) to make sure nothing in the
  shared mode handling changed.
- Save states taken in the middle of a plane mode blit (shifter and pattern
  state) and in 2-screen mode with A4h/A6h on page 1, loaded in a new session.

# PC-98 BIOS: what is left from the PC-9821 BIOS ROM decompilation

The early 1990s PC-9821 BIOS.ROM and ITF.ROM in ~/emu/pc98a were decompiled
(rea/Ghidra plus ndisasm listings). The keyboard, INT 18h text, calendar,
printer, disk result codes, memory switches and the boot text mode now follow
the ROM. These differences are still open. ROM addresses are FD80:xxxx unless
noted.

- RS-232C: the 8251 at 30h/32h and INT 19h are done (COM1 with any serial
  backend). Open: synchronous mode, the TxRDY/TxEMPTY interrupts follow the
  8250 model (cleared by a THR write) rather than the 8251's level signals,
  and only the 8251 state is in save states (PC98_RS232C, optional): the
  serial ports themselves (CSerial FIFOs, line state, backends) are not.
- RS-232C COM2 and COM3: the PC-9861K and PC-9801-101 extension boards are
  done ("pc-98 rs-232c board" in [pc98], default none; 8251s at B1h/B3h
  and B9h/BBh, control ports B0h/B2h; rate:<bps> and irq:<n> in the
  serial2/serial3 parameters are the jumpers). The PC-9801-101 adds the
  FIFO registers 0-5 behind B4h/B5h and B6h/B7h and port B8h.
  Guesses to check on a real board: B0h/B2h bits 2-0 are enables (the notes
  call them masks), CI/CS/CD there are active low as on port 33h, and
  channel 3's "INT4" is INT41 (IRQ 10). PC-9801-101: registers 0-4 work like
  COM1's 130h-138h; the speed register (5) rate applies without the 8251
  clock factor and only from 0011b up (below that the rate jumper applies);
  B8h reads DIP switch 2-2 on and 2-1 off. Open:
  - PC-9801-101 shared interrupt mode (DIP switch 2-1, B8h bits 1-0), the
    synchronous modes of register 5 bits 5-4, registers 6-7, and the Plug
    and Play EEPROM at BAh (B8h bit 4 DO reads 1).
  - The built-in "2nd CCU" of later PC-9821 models, a 16550 (also used for
    the infrared interface). io_rs.txt does not give its ports or IRQ.
  - DOS INT DCh CL=0Eh for channels 1-2 goes through RSDRV.SYS's extension
    board support (0060:17FAh) and still returns FFFFh.
- RS-232C primary port extensions (io_rs.txt): port 34h, FIFO mode
  (130h-138h) and V-FAST mode (13Ah) are done, always present. Guesses to
  check on a real PC-9821: reading port 34h acknowledges the signal change
  interrupt, its bits 2-0 read 1 for an active signal, 132h bits 3 and 6
  (unknown in the notes) read 0, 13Ah bits 3-0 = 0 is taken as 115200 bps,
  and the FIFO mode interrupts still follow the port 35h enables. Open:
  port 434h (bit 6 clock divided by 4, with conflicting polarity notes; bit
  0 disconnects the port), the FIFO trigger level, and the models without
  these ports (PC-9801, early PC-9821) cannot be selected. The 8251 clock
  of 9.8304 MHz on PC-9801P/NX/C, PC-9821Af/Ne and later only matters for
  rates above 9600 bps, which DOSBox-X already allows.
- INT 1Bh floppy: end of track, retries, BX=0, DMA channel 3, sense, AH=03h
  and the 04B0h routing table are done. Open: AH=83h (2-mode density
  setting: 05CBh, 0485h, 0480h bit 4, ports BEh/94h) only returns 00h;
  AH=03h does not reset the FDC or recalibrate; there is no separate 640KB
  interface (DA 7xh/Fxh use the same drives, AH=03h adds none to 055Dh);
  DA 3xh/Bxh (1.44MB, not in this ROM) have no parameter table, so no EOT;
  the GPL values of the tables are not used by the floppy emulation.
- INT 18h AH=42h follows the ROM. Open: without AH=30h/31h (0597h bit 7
  clear) the ROM's AH=31h call returns the caller's AL/BH, and AL bit 0 set
  sends the call down the (then empty) AH=30h path; not emulated. The ROM's
  GDC re-SYNC with the timing tables on the clock switch, ZOOM 0, the drawing
  mode, TEXTW pattern and display restart are reduced to the clock, pitch
  and 054Dh. Standard (15KHz, 054Ch bit 6 clear) resolution is not emulated.
- INT 18h AH=43h-4Dh follow the ROM (tested against the ROM routines run in
  DOSBox-X). Open: AH=4Ah does not wait for vertical sync first; AH=44h
  writes port 6Ch, which DOSBox-X does not emulate (standard resolution
  only). Like the ROM, AH=45h-49h take CH bit 6 alone for the second G-RAM
  half, also for CH=C0h; confirm on real hardware. The LIO code
  (pc98_lio.cpp) ORs the GDC command 22h/23h into 054Dh, which sets bit 5
  (5MHz GDC), and does not update the pattern copy at 054Eh.
- The alternate INT 18h at F6A0 (0597h bit 7): AH=30h/31h, 30-row text and
  the AH=0Ah/0Dh/0Fh/10h/14h variants. AH=30h should update 0459h bits 0
  and 3.
- Boot values: 0480h bit 6, 0484h (CPU class), 0486h (CPU reset DX), 0400h
  bit 1, 0597h = 84h (DOSBox-X 86h), master PIC mask 7Dh and slave FFh at
  hand-over, INT 08h/09h/18h-1Ch vectors in segment FD80.
- Floppy disk change: only swap-list swaps (swap key, IMGSWAP) take the disk out
  for one second; mounting another image with IMGMOUNT does not. The INT 1Bh
  emulation does not use 055Eh/0564h or the FDC interrupt.
- NFD images: the write-protect flag (header +114h) is not used; three NFD games
  in the p1-disk set (nfd-r1-image-1, unk6, unk1) crash DOSBox-X (signal 11) at
  boot, before and after the per-track change.
- Keyboard: the full-buffer beep lasts a fixed 30 ms (the ROM uses a CPU
  speed dependent delay loop) and the program keeps running meanwhile.
- Save states do not include the memory switches, their write enable or the
  INT 1Ch AH=01h calendar offset.

# PC-98 N88-BASIC emulation: what is left

The emulation is in `src/ints/pc98_n88basic*.cpp`; the ROM analysis and the
comparison method are in N88-BASIC.md. Items marked "ROM:" were checked
against the real ROM with DISK BASIC (Adventureland's module) loaded.

## Statements and functions not emulated

- RS-232C: OPEN "COM:" and the terminal mode of TERM (the spec is checked
  like the ROM, then "Feature not available"). The ROM uses INT 19h at
  40FD, 4228, D508, DFFE, F508 (not analysed).
- COPY checks its argument but does no hard copy (ROM: INT C0h, FD20:0008,
  to the printer with ESC sequences). The COPY key (INT 05h) is not handled.
- MOTOR keeps the flag and calls INT 1Ah; the cassette device is not
  emulated.
- FPOS(n) of an open file gives "Feature not available" (ROM 46DD: the
  physical sector of the position, [FCB+1A] * sectors per cluster +
  [FCB+1C]); the disk layer reads whole files and has no FCB positions.
- Not yet compared with the ROM: DRAW (the ROM's own handler is an INT C6h
  error, but the ROM waited on it with the module loaded), the GP-IB
  statements (CMD, ISET, IRESET, POLL, RBYTE, WBYTE, SRQ) and IEEE, SEARCH,
  KEXT$, KPLOAD.
- The hex JIS-code entry key in normal input (FAh, scan B5h when [448h] bit
  7 is set) was implemented from the ROM code but not compared; only KINPUT,
  where hex entry is always on, was.
- FILES on a 2D (320 KB) disk: the ROM halves the sectors-per-cluster
  divisor for template type 9000h; the unit of [FCB+18h] there was not
  checked, so the cluster counts may be off on 2D disks.

## Behaviour to check or finish

- PRINT USING: only the format parser was read in the ROM; rounding and
  `%` overflow output are not traced.
- WINDOW: MAP and the drawing statements match the ROM (no y flip, single
  precision scaling); the CIRCLE dots differ, see below.
- HELP key: the error position comes from the emulation's last token read
  (the subscript for subscript errors). Errors other than the ones compared
  (syntax, subscript, STOP, Break) may point a token away from the ROM's
  [06E8].
- EDIT mode paging reads 80 cells per row like the module; 40-column mode
  (WIDTH 40) is not compared.
- Ctrl+O (output suppression toggle, event 0400h, message at E800:0C13) is
  not emulated.
- Timer units of INPUT WAIT, BEEP length and ON TIME$ rely on reading port
  5Eh as the upper word of the 307.2 kHz timestamp counter (inferred).

## Known differences in the comparisons

- gamepack1 and uruma: timing of animations differs from the real ROM
  (b_gp, b_uru in the regression set).
- anotgen calibrates its text speed with TIME$, so it varies between runs
  on both builds.
- A few circle and ellipse dots differ (8 symmetric dots per circle also
  without an aspect ratio): DOSBox-X's LIO GCIRCLE uses a scaled Bresenham
  circle, the ROM a midpoint algorithm on 8-byte values per quadrant arc
  (F990:08C8, loop from 0D4Ah; see N88-BASIC.md "Graphics").

# PC-98 MS-DOS (IO.SYS) emulation: what is left

Notes in PC98-DOS.md (from MS-DOS 5.00A on ~/emu/pc98a/boot.dsk).

- INT DCh CL=14h AX=0/1/8000h and `ESC [ ? 5 h/l`: the PC-H98 extended
  attribute mode (INT 18h AH=2Ah/2Bh, background colors) is not emulated.
- RSDRV.SYS is not emulated: INT DCh CL=0Ah does nothing, CL=0Eh functions
  0 and 1 only return 0 / store the parameters.
- The DA/UA list at 0060:006Ch is still the fixed A0h/90h list; it should
  follow MOUNT/IMGMOUNT, and CL=13h attributes (bit 7 two logical drives on
  one physical drive) and 0060:0038h/013Bh with it, and the drive counts
  (0060:00AC-00AEh, CL=80h +0Ch-0Fh). The CL=80h partition data already comes from the
  images.

# MCGA emulation

- Character generator (font) loading is emulated (vga_other.cpp): CRTC 12h
  bit 7 loads the half in bit 5 from the image at CRTC 13h * 200h at once,
  and the BIOS does AH=11h as the PS/2 Model 30 BIOS. Not known: what CRTC
  14h (FFh for text) and 12h bit 6 do, how long a load takes on the real
  hardware (the BIOS polls bit 7), how many scan lines it loads (16 here),
  and whether attribute bit 3 is what selects the half with 512 characters.

# Pro AudioSpectrum emulation

- [x] Built-in MS-DOS driver (user, 2026-12-26): `src/hardware/pasdrv.cpp`, `[sblaster]` `pas driver` = auto (on with
  sbtype=pas, pasplus, pas16), `pas irq` and `pas dma`. INT 2Fh AH=BCh, state table, function table, device MVPROAS with
  the command language. Test: `src/tools/pastest`, compared with MVSOUND.SYS 3.15 and 3.24. Without a driver the user's
  DOOM (DOOM19S) has music but no sound effects, with it both, as loud as with sbtype=sb16. Also checked: Heretic, Duke
  Nukem 3D ("MVSOUND.SYS not loaded." without it), Inca (device commands), DOS boxes of Windows 3.1 in standard and
  enhanced mode, save states, guest MS-DOS 3.3 with the real driver.
  - Mixer select 0 is the output mixer and 40h the input mixer (78Bh data bit 5). Media Vision's C header COMMON.H has it
    the other way round, the assembler headers, MVSOUND.SYS 3.15 and the Windows NT driver agree on this.
  - A level of 50% is half the amplitude, not half the steps of the chip as with MVSOUND.SYS: Inca sets three controls in
    a row to 88%, 55% and 50%, about -68 dB with the attenuation tables of pas.cpp. With the real driver it is nearly
    silent here. So those tables (from 86Box) may fall too fast, a measurement on a real card would tell.
- [x] The card in save states (user, 2026-12-26): component "PAS" (pas.cpp), loaded after "DMA" and "Mixer" and before
  "PASDriver" and "Pic" (the components load in alphabetical order). Test: `pastest.py --savestate`, also in a new process
  with another IRQ and DMA channel. Found with it: the DMA state had no transfer mode, so in a new process no card got data
  until the guest programmed the channel again (sb16 too), and a callback that is not in the table of dma.cpp was read
  from beyond the end of the table.
- [x] Pro AudioSpectrum leftovers: the volume keys (Ctrl+Alt+U/D/M) and INT 2Fh AX=BC05h of the DOS driver, and the FM level of
  `pas` and `pasplus`. The LMC835 of these cards is an equalizer that is used as a mixer: bit 6 of a level selects the input or
  output mixer and is not part of the loudness, and "flat" is off. The table had it as one range of 24 dB. That was the reason
  for the FM scale of 7f7f3de92, and FM at 0% could be heard. Now all three cards are equally loud (`pastest.py --levels`).
  MVSOUND.SYS 3.24 oddities in the emulation: see `src/tools/pastest/README.md`.

# Recording from the host's microphone

- [x] (user, 2026-12-29) Does recording from the host's microphone still work with the Sound Blaster, and can the other
  cards use it? It gave sound, but at the wrong pitch, with gaps, and noise in 16 bits. Fixed in 3fd137fd3, with a checkbox
  and a submenu in the Sound menu. Checked with the 64-bit MinGW build under Wine and a 1000 Hz tone from a private
  PipeWire: Sound Blaster 16 and Pro (8 and 16 bits, mono, stereo, direct mode), WSS, GUS, AC'97, HD Audio.
- [ ] Test in Windows with a real microphone; a Visual C++ build; the Sound Blaster Live! with the microphone (it is open
  only while a capture buffer is active, so the monitoring of the input is silent without a recording).
- [x] (user, 2026-12-29) Linux and macOS, also with SDL1. Done in 177dee102 without SDL: ALSA's default device and a CoreAudio
  audio queue. Sound Blaster 16 and Pro, WSS and GUS checked with SDL1 builds and a 1000 Hz tone (Linux: a private
  PipeWire; macOS: made in a test copy at the pace of a virtual input).
- [x] Linux with SDL2 checked in the same way (2026-12-30), also with the ES1370, ES1371 and ES1373.
- [ ] Linux and macOS: test with a real microphone, AC'97, HD Audio and the Sound Blaster Live!. macOS: an SDL2 build, the
  permission question of the app bundle (does the sound start after "Allow", or only at the next recording?), the menu,
  an input with two channels.
- [x] 32-bit MinGW builds had no microphone: `__MINGW64__` is only set for 64-bit targets. Fixed in 2144c2ebe. Checked with a
  32-bit SDL2 build (GCC 13) under Wine and a 1000 Hz tone: Sound Blaster, Sound Blaster 16 and WSS. GCC 7.3 of `lowend-bin`
  compiles and links the code. Not tested: Windows itself, XP (no WASAPI, silence expected), complete lowend, lowend9x, HX-DOS
  and SDL1 builds, the toolchain of the GitHub builds, Visual C++ with the local PKEY_Device_FriendlyName.
- [x] The ES1370, ES1371 and ES1373 recorded silence only: "recording source" added in 65e355050 (apcitest.py --record).
- [x] ES1370/ES1371/ES1373: they recorded silence from "stereo mix" (what the card plays). Now the ADC gets both DACs
  through the mixer of the ES1370, or the stereo and mono mix of the ES1371/ES1373 (`apcitest.py --loop`), d5dcd51b4. Tried with
  Ensoniq's driver on Windows 95: by default it records all inputs, playback and microphone together, "Wave" only the
  playback. With the ES1371 on Windows 2000, "Sum" is the playback; the driver sets 22.5 dB of record gain for it, so loud
  sound clips. The CD, aux, phone and video inputs are silent, nothing is connected to them.
- [x] Pro AudioSpectrum and PC-9801-86: they did not record, except for the Sound Blaster part of the PAS. Added in
  980a035f1, with a CS4231 for PC-98 mode ([wss] wss=true). Tests: `pastest.py --record`, `src/tools/pc98sound`. The
  microphone was tested with the 86 board (Linux, virtual microphone). The PC-9801-14 and -26K have no input.
- [ ] Not tested with real software: recording programs for the PAS and the 86 board, and the PC-98 WSS with the drivers of
  Windows 3.1, 95 and 2000 for the PC-9821. 0F48h and 0F49h ("details unknown") and 0F4Ah/0F4Bh are not emulated: look
  at what the drivers do with them.
- [x] The PAS and the 86 board recorded only the chosen source, not FM music or a CD. Since b9485f3c4 the PAS records what is on its
  input mixer (FM, CD, line, microphone, PC speaker, on the PAS 16 the Sound Blaster part, which is not tested), each with
  its level there. "recording source" is the line input or the microphone, whichever is louder. The 86 board has two
  volumes for the A/D converter at A466h, 001b for FM and 011b for line and CD. The cards get the sound of the other mixer
  channels from `MixerTap` (mixer.h). Tests: `pastest.py --mixer`, `pc98sound.py --only mix`.
- [x] The sample ports of the PAS (F88h, F89h), without DMA: playback, recording and the sample interrupt (341872026). Used by
  Leather Goddesses of Phobos 2 (`MADE -a -m LGOP2`, timer 0 divisor 149, mono) and the demo of Star Control II
  (`SC2_DEMO /s:PAS`, divisor 142, stereo bit; not on the PAS 16). Both write one byte per period from the timer of the PC. Most
  other drivers only write silence there before they start DMA. It is on while DMA and the buffer counter are both off. F88h
  is in PAS16REG.TXT ("Code Blue", 1993); nothing was found about F89h, the high byte of 16 bits is an assumption. Not tested on
  a real card or by ear. Test: `pastest.py --direct`, also with `--savestate`.
- [x] 86 board: the volumes of FM (A466h 000b) and of line and CD (010b) for the output, and the mute (A66Eh). The volumes after
  a reset are those that the ITF writes (00h, 2Fh, 40h, 6Fh, AFh): FM and CD are heard, PCM is silent, and nothing is recorded
  before a program sets 001b and 011b. The curve of the volumes is not known, linear is a guess. Bit 7 of A466h (FIFO full) never
  came during playback, now it comes at 32 KB. Done in 025c37117. Test: `pc98sound.py --only vol mix`. Not tested: NEC's drivers.
- [x] PC speaker: its sound was squeezed whenever something rendered the mixer within a millisecond: AdLib register writes, a
  program that reads the DMA counter of the PAS, "sample accurate=true". Each change of the output now has an absolute
  time, and the callback renders only the time it is asked for. `CheckPITSynchronization` also lost or added an edge if
  the timer and the speaker were on different sides of it. Fixed in bffdb3b6d. Test: `src/tools/spktest`.
- [x] Sound Blaster 16 in PC-98 mode: recording and playback are right with all IRQs and DMA channels (`src/tools/pc98sound`,
  sb-*). 16-bit recordings were partly heard from the speakers, fixed in 25964edaf. PC mode with 16-bit sound on an 8-bit DMA
  channel had the same fault, not tested there.

# Moving I/O ports: ISA Plug & Play and PCI

- [x] ISA Plug & Play devices have to move their base I/O port when the guest OS changes the ISA PnP configuration, as they
  do with the IRQ and DMA channels (user, 2026-12-30). NE2000, AHA-1520 and InterWave did already, the Sound Blaster 16
  PnP and its relatives (`SB16_PnP`) since 2026-12-30 (9dd0b5986). Test: src/tools/sbpnptest.
  - Windows 95 and 98: moved to 240h in the Device Manager, while Windows runs, it plays sound there, also after a restart.
  - With the DSP move the mixer and the FM ports of its range. 388h, the MPU-401, the game port and the wavetable of the
    AWE cards have registers of their own. The wavetable only moves within 6xxh, Axxh and Exxh (`emu8k.cpp` decodes the port).
  - Register 30h (activate) works. But the MPU-401 and the game port stay at their configured ports if the card gives them
    none: Windows often has them as devices of their own, and the card gets a configuration without them then.
  - A configuration without 388h leaves DOS games in a DOS box without an AdLib card, as on a real card.
  - After a restart of the guest the card was listed once more each time, fixed too.
  - Second card (`sblaster2`) and moves onto the ports of a GUS, an NE2000 and the other card and away again: work (2026-12-31).
    Two cards of the same type had the same serial number, and Windows 98 took a second SB16 PnP for a wavetable device, both
    fixed (58322a143). Windows 98 lists two SB16 now, and a second game port with nothing behind it (4d4f67d30).
  - Windows 98 plays different tones on both cards, one after the other and at once (recorded, 2026-12-31). It uses the
    settings of dosbox.conf: 220h, IRQ 5, DMA 1/5 and 240h, IRQ 9 or 10, DMA 3 with 6 or 7.
  - Code 15 in the Device Manager and no sound: another device has the ports or the IRQ. In the test image that is a separate
    "MPU-401 Compatible" with 330h and IRQ 9, which stops the first card, and a second one with IRQ 9. It keeps them when it is
    disabled: remove it, or choose a configuration without the MPU-401 for the card.
- [x] PCI devices have to move their I/O ports when the guest OS changes the base address registers in the PCI configuration
  space (user, 2026-12-30). All of them did, with two faults, fixed on that day (ac2af5b0a). Test: src/tools/pcimove.
  - AC'97, AudioPCI, Live!, USB (UHCI) and the bus master IDE took over each byte of a 32-bit write. For a moment they were
    at the address made of the new low byte and the old high byte, and a device that is there lost its ports for good.
  - RTL8139, RTL8029, Am53C974 and BT-948 waited for the last byte and did not see a 16-bit write.
  - Now `PCI_Device::config_written()` is called once after each write of the guest. New devices should move in it.
  - Windows 98 moved the UHCI controller to D420h in the Device Manager. Linux 6.18 with `reserve=0xE000,0x1FA0` moves AC'97,
    ES1371 and the Live!, and they play as before. Not tested with Windows XP.
- [x] The memory window (BAR0) of the S3 cards and of the DOSBox-X video device moves, and the memory bit of the command
  register works (88e8e9a1a). `S3_LFB_BASE` follows, the VESA BIOS reports it. Test: src/tools/lfbmove.
  - Linux 6.18 with s3fb moves it with `reserve=0xE0000000,0x4000000`, all pixels were wrong before. Windows 98 runs with a moved
    window, but did before too, its S3 driver sets CR59/5A itself. Not tested: Windows 3.1 and XP.
  - On a real S3 a write to CR59/5A also changes BAR0. Not done, so the driver of Windows 3.1, which puts the window to A0000h
    for a DOS box, does not change the PCI register.
  - Found on the way (673bfdf71): no linear framebuffer on machine=svga_dosbox with -fastlaunch, nor after loading a save
    state that has it at another address than the session.
- [x] HD Audio and AHCI took over each byte of a memory base address on its own. No guest could notice it, the new test passed
  before too. They use `config_written()` now (748e938f9). Test: src/tools/pcimove, `pcimmove.c` moves the memory ranges of
  HD Audio, AHCI, OHCI, EHCI, BT-948 and RTL8139. Linux 6.18 with `reserve=0xF0000000,0x200000` moves HD Audio and AHCI, sound
  and disk work there. Not tested with Windows 7.
- [x] Two devices at the same I/O ports: when one moved away, the other had lost the ports too. Fixed 2026-12-30 (418a21304):
  `IO_Owners` in iohandler.cpp knows all of them in the order they came, the last one answers. Test: src/tools/pcimove.
  A write still goes to the last one only, on a real PC two ISA cards both take it.
- [x] Linux 6.18 with ata_piix and `pci bus master=piix3` or `piix4` did not recognize disks and CD-ROM drives: "failed to
  IDENTIFY (I/O error, err_mask=0x2)". Fixed 2026-12-30 (0d7318762). Its driver reads the data port with 32-bit accesses, as a
  PIIX allows. DOSBox-X made one access to the data port and one to port+2 of them without `enable pio32=true`, so half of
  the data stayed in the drive. The channels of the PIIX function take them now without the setting.
  - Disk (8 MB, read and written) and CD (6 MB) compare equal with DMA and PIO. Windows 98 on the PIIX4 works as before.

# Sound Blaster 16 emulation

- [ ] Port 624h (base+404h): do all Sound Blaster 16 cards have a configuration register there to read the IRQ and
  DMA settings from, or only the SB16 that Creative made for Tandy? Tandy's setup on the Windows 3.0 Multimedia
  Extensions CD reads it (decomp-001 "Microsoft Windows/3.0-media-edition/Knowledge.md" section 5: bits 5-4 IRQ
  2/5/7/10, bit 2 HDMA 6/5, bit 1 DMA 3/1, the card is taken for present with bit 6 or bit 4 set). Until that is
  known, only `sbtype=sb16tandy` answers the port; `sb16`, `sb16vibra` and `awe32` leave it unanswered (FFh).
  Also open on the Tandy card: what bits 0, 3, 6 and 7 mean (bit 6 is always set here, an inference so that IRQ 2
  and 7 pass the presence check), whether the register follows the IRQ/DMA set through mixer registers 80h/81h (it
  does here) or only the jumpers, and how the card reports IRQ 9 or DMA 0/7. Tandy's SETUP.EXE with sbtype=sb16tandy
  at IRQ 5, DMA 1, HDMA 5 writes `Tandydma=1`, `TandyHdma=5`, `audio=sb16snd.drv,220,5,405` and `[sndblst.drv]
  int=5, dma=1, hdma=5` (with sbtype=sb16 it reads FFh and writes IRQ 10, DMA 3, HDMA 6 whatever the card's settings).

## Sound Blaster 16 ASP/CSP

- `enable asp=true` covers detection (version, mode register, registers, the 2 KB RAM through register 83h), the
  codec parameter read back (05h a b, then 03h returns b), and microcode downloads (01h, status 0, length - 1 low
  and high byte, code, final status; then 03h returns 55h; SB16.VXD at 81A4h in its code object). Microcode is
  recognised by CRC-32: only the `main` of Windows 95 WFM0200A.CSP (Creative ADPCM, 0cdf3019) is accepted, and
  while the mode register is 70h (run) 16-bit DMA playback is decoded natively (4 nibbles per word, high nibble
  first, stereo L = high nibble; decoder identical to the software codec WFM0200.ACV, verified sample for sample).
  Other microcode (WFM0201A, Fast Speech 8/10 WFM0202A/WFM0203A) gets a non-zero final status, and the Windows 95
  driver decodes in software. Windows 3.1 CSPMAN 3.52 never uses the chip (it only enables the CSP when GetVersion
  reports Windows 95).
- Open, needs a real SB16 ASP card: the Windows 95 driver pads the end of a Creative ADPCM stream in the DMA buffer
  with 00h bytes. With the software codec's decoder nibble 0 is +step/8, so the padding ramps the output up and
  gives a DC thump when the stream ends. The real CSP may decode differently (a predictor leak, or nibble 0 = no
  change). Also check what 01h, 03h and the download status bytes return on the real chip, what codec parameters
  81h, E0h, 00h, 01h and the pause parameter 80h (FFh pause, 00h run) do, CSP recording (encoding, not emulated:
  recording DMA stays PCM), and what a non-ASP SB16 does with 01h and 03h (unanswered here when the ASP is off).
- What the microcode is: ST18932 machine code, not 8051 code (the 8051-family chip is the DSP, with mask ROM
  firmware). The ASP/CSP (CT1748A) is an SGS-Thomson ST18932 core reached through the DSP (commands 01h, 03h, 04h,
  05h, 0Eh, 0Fh). Source: mkarcher, VOGONS "Tests/Info welcome: Reverse engineering the SB16 ASP/CSP" (t=86739,
  March 2022; read through web.archive.org 20230430172030). The ST18932 is mostly binary compatible with the
  ST18930, whose data sheet (December 1988, instruction set in section 5) is in the bitsavers "1989 SGS Modem
  Databook and Applications" (components/sgs/_dataBooks, databook page 553). Program space 512 32-bit words,
  ERAM 512 16-bit words, XRAM 192 and YRAM 128 words (an ST advertisement: four 512x8 program RAMs and a 512x16
  data RAM). The CSP throttles playback DMA to 50% (A-law/mu-law) or 25% (ADPCM) of the PCM rate.
- Program format: Creative obfuscates every byte with the bit permutation (x&A0h)>>5 | (x&50h)>>3 | (x&0Ah)<<3 |
  (x&05h)<<5 (its own inverse). A program is little-endian 32-bit instruction words, then a 16-bit checksum (sum
  of the obfuscated bytes) and a 16-bit program ID that the DSP keeps in its RAM. DOS WOxxxx.CSP (playback) and
  WIxxxx.CSP (recording) are plain programs; Windows WFMxxxxA.CSP are RIFF `CSP ` files (`iver`, `LIST func` with
  `desc`/`effc`, `LIST code` with `init` and/or `main`, `LIST INFO`); `init` programs set up the data RAM before
  `main` replaces them. Corpus: ~/emu/win31wfw/SB16/CSP (WO/WI0006 A-law, 0007 mu-law, 0200 Creative ADPCM;
  WFM0001A QSound/PCM, 0006A, 0007A, 0011A IMA ADPCM, 0200A, 0202A/0203A Fast Speech 8/10), Windows 95 WFM0201A,
  linux-firmware sb16/*.csp. The disassembler src/tools/csp/st18dis.py decodes all 19 programs:
  checksums match, every branch target is inside the program. Unknown are only the ST18932 extension opcodes
  64xxxxxx/66xxxxxx (top bits 011001) and 68xxxxxx (011010), 2 to 28 per program. The software codec's step table
  (E6h, 133h, 199h, 200h, 266h, 1FFh, 7FFFh) is in WFM0200A at words 018h-028h, so the CSP decodes Creative ADPCM
  with the same algorithm. I/O is memory mapped in ERAM at 800h-808h; programs wait on BE3/BE5 and test BS0/BS1.
- Goal: emulate the CSP itself, running whatever program the guest downloads (Creative's and homebrew), instead
  of recognising microcode by CRC. Stages:
  C1. Disassembler: src/tools/csp/st18dis.py (done). An assembler later for homebrew tests.
  C2. Work out the ST18932 extensions (64/66/68xxxxxx) and the I/O map: ERAM 800h-808h, BE3-BE6, BS0-BS2, RIN/ROUT,
      the DSP side (0Eh/0Fh registers, 04h mode, 05h parameters, 03h), from the programs and the drivers.
      DSP side, done from the decrypted DSP 4.13 ROM (doslib-ai hw/sndsb/roms/ct1741/mame, 8051, Ghidra): the
      CT1748 is 8052 external data (MOVX) registers 80h-83h, and only the 0xh command group touches them:
      0Eh r v = MOVX write any register r, 0Fh r = MOVX read; 04h v writes 82h (mode), 08h reads 82h; 05h a b
      writes 80h = a then 81h = b; 03h reads 80h; 02h x writes 80h = x, 81h = F2h and polls until 80h reads F2h;
      0Bh n / 0Ch n do the same handshake with C0h/C1h, then n+1 (a, b) pairs written to 80h/81h (0Bh) or two
      bytes read from 80h per item (0Ch); 06h/07h increment/decrement a lock counter (IRAM 2Bh), 0Ah reads it, 09h
      returns the program ID. 01h (download): ignored while the lock counter is non-zero, else status 00h; 80h =
      00h, 81h = 00h; length L (low, high); 82h = 8Ch, 8Ah; L-3 code bytes to 83h with a 16-bit byte sum; 2 checksum
      bytes; 82h = 00h, 70h (run); status 00h if the checksum matches and 80h reads AAh (the program writes AAAAh
      to ERAM 808h at startup), else FFh; then 2 program ID bytes. So writing 81h presumably delivers 80h:81h to
      ERAM 808h and raises the CSP's mailbox interrupt (vector 4 in Creative's programs), and the CSP's writes to
      808h are read back through 80h. Program side so far: vectors 0 (reset), 1 (unused, loops), 2 (reads ERAM
      806h/807h: ADC input?), 3 (jumps through a table after E0 = 800h: playback DMA data?), 4 (mailbox command
      dispatch on the high byte: E0h, D0h-D7h, 80h pause/run, 81h, AAh). The current emulation's 2 KB "RAM" behind
      register 83h is the 512-word program RAM.
      Program side (WFM0200A, with a scratch Python simulator of the ST18930 semantics): the init reproduces the
      step table in XRAM 1Bh-24h (pointer at 1Ah) and writes AAAAh to ERAM 808h, then waits for BE3, reads ERAM
      800h/801h, waits for BE5, executes 68830000 (probably interrupt enable) and loops; everything else runs in
      interrupts. Vector 4 (mailbox): reads 808h, commands below 80h store the data byte as a parameter, others
      dispatch (81h sets the stream format and installs the playback handler, X[0Fh] = 181h), and replies through
      808h. Vector 3 (sample tick): E0 = 800h, jumps through X[0Fh] (idle: level meter at 1D1h). Vector 2: stores
      ERAM 806h/807h (ADC input) in X[2]/X[5] and jumps through X[0Eh] (the encoder at 0CBh when recording).
      Output: X[14h]/X[15h] to ERAM 804h/805h (DAC left/right), with SVR ... mid=10 (an ST18932 extension, maybe a
      DMA request) and X[16h] toggled. Playback reads DMA words from 800h/801h. The decoder (181h) tests bits 14-12
      of the input word against step, step/2, step/4. Unknown and needed next: ALU code 1Eh (not in the ST18930
      table; applies the sign: prediction +/- difference), the P (multiplier) to ALU scaling, INI J dest EF, the
      SVR bits 21-16, and the 64/66/68xxxxxx opcodes; also which of the BE/BS conditions are the sample clock.
      ST18933 data sheet (~/doc/ST18933.pdf, 30 scanned pages; OCR with tesseract) refers to a separate
      "ST18932-CORE & EMULATION CHIP SPECIFICATION" (not found) for the core, but lists its features: 60 ns
      cycle, 16x16=32 signed and unsigned multiplier, 32-bit barrel shifter and ALU, four 32-bit accumulators
      (the examples name a, b and d), 4-level 32-bit FIFO, 2-level stack, 8 external interrupt sources, loops up
      to 256 x 32 instructions, pointers E0, E1, C0, C1, C2, 192 + 128 words XRAM/YRAM, 8K linear E/C space. Its
      peripherals drive the core's BE2/BE3 (edge) and BS1-BS3 (level) inputs as "branch/interrupt signals". The
      assembler examples (appendix 5) show ST18932-only syntax: `rini csta cpr|nocpr|form|noform` (a second init
      instruction for a CSTA mode register; likely one of the 68xxxxxx forms), `rts`, ADDS/SUBS shifting by a
      BSC register instead of the fixed 4, `lsr 16 x a` on 32-bit accumulators, `opdi st d lcr`. No bit
      encodings, and no meaning for ALU code 1Eh.
      Python model of the core (src/tools/csp/st18sim.py; test st18test.py, 2026-12-06) runs WFM0200A's
      Creative ADPCM 4-bit playback bit-exact against the Win95 driver's software decoder plus a predictor
      leak (see the multiplier below): all 22042 samples of a test file plus random
      streams that clip and hit both step limits. Semantics this needed, all from that one program:
      - ALU is 32 bits; 16-bit memory, immediate and T operands enter bits 31-16; Z-bus and stores take bits
        31-16; P (16x16 signed product) enters unshifted, so LSLB P puts p>>8 in the high half.
      - In MODE=REAL (INI bits 23-22 = 1) ALU results keep only bits 31-16 (otherwise negative steps were one
        low from the dropped fraction bits).
      - P = M*N two instructions after M or N is loaded, and it keeps that value (ST18930 sheet: "the result
        of a previous multiplication is written in the P register during the same cycle"; 0202A reads P four
        instructions after its load). I first had P valid for one instruction only; that was fitted to the
        ACV decoder and is replaced by the OPIM rule below.
      - Z->T happens before the ALU reads T (ADD T,B with Z=A Z->T adds A).
      - The OPDI/OPIM accumulator operand is A even when the result goes to F (compare-into-F idiom).
      - ALU code 1Eh: R, negated if SR is set; L is ignored in every form (SR from the previous ALU result;
        the ADPCM decoder sets it with TRA of the input word just before, so the nibble sign is bit 15).
      - LSLB sets CR from bit 24 (last bit out), LSRB from bit 7; the step-limit check branches on it.
      - BRC source code 1 is A (only code used in the corpus, always after loading the target into A).
      - An R-bus memory operand is only read when the ALU code uses R (or R->N loads it): the programs often
        name ERAM 800h/801h as an unused R operand, and a real read of 800h would consume a DMA word.
      Mono playback writes the same sample to 804h and 805h.
      Results (st18test.py): Creative ADPCM, A-law and mu-law playback (WFM0200A/0006A/0007A) and A-law and
      mu-law recording (vector 2, every 16-bit input value) all match bit for bit. References: the Win95
      driver's ADPCM decoder; G.711, with the encoders taking |x| first (code 1Eh), so a few negative inputs
      differ from Sun's g711.c. mu-law playback needed nothing beyond ADPCM. The rest came from A-law:
      - The FIFO is read oldest-first and each Z-bus/SVR/BRC read removes the entry (data sheet: an entry
        written at N is readable at N+2 in REAL mode).
      - SVR with bits 21-16 = 2 writes a 5-bit shift count; a shift instruction with low bit 3 set (disassembled
        "low4=8") shifts by that count instead of its own field.
      - INI LCD: J bit 7 is bit 4 of the loop length (A-law's loop is 22 instructions).
      - Four programs use ALU 1Eh as absolute value (SUBR; B NOT SR; 1Eh).
      - BRC branch source is bits 14-12 as in the ST18930 sheet (NONE F A B T); I had read bits 15-13.
      Guesses that fit A-law exactly but rest on few uses (disassembled as SVR2/RINI/NORM):
      - Top-6 19h (64-67xxxxxx) is an SVR-style transfer from a second register bank (source bits 25-22,
        bit 0 Z->T): 64c00001 = T <- r3, r3 = the shift count. 66xxxxxx uses r8 (unknown).
      - Top-6 1Ah (68-6Bxxxxxx) is a second INI ("rini" in the ST18933 examples) writing control register
        bits 25-22 with bits 21-0. r1 with bits 7-6 = 3 limits shift-count writes to bits 15-11 (A-law
        decoder 10: makes the exponent-0 shift 10 instead of 11; encoder 7, then 8); r1 = 000040 turns it
        off. Bits 10-8 (always 4) might be a lower limit. r1 bits 7-6 = 2 (68406880, 68408080) precede the
        ADDS loops in WFM0201A, probably the programmable ADDS/SUBS shift (BSC). r0 (6821d1ff etc.) and r2
        (68830000 after start-up, 68800030, 688ef0ff) look like interrupt/IO control.
      - ALU 1Fh = normalise: count of redundant sign bits of L (A-law encoder exponent).
      IMA ADPCM recording (WFM0011A, program ID 0000h, desc chunk format tag 0011h; it has no playback path)
      matches a Microsoft IMA ADPCM encoder byte for byte, stereo and mono (st18test.py -rec [-mono]):
      - The file's init chunk must run first: it builds the step table and constants in YRAM, and the main
        program then runs on that data RAM (the driver presumably downloads init, then main).
      - Mailbox 81h configures (data bit 0: 1 mono, 0 stereo), 80h with data 0 starts. The program drops the
        first 100 input samples, then writes 2048-byte (stereo) or 1024-byte (mono) blocks to 802h/803h
        through a 16-word XRAM ring buffer. Stereo writes word pairs (802h then 803h); mono writes 802h only.
      - Block header index = the index after coding the header sample with the running predictor; the
        predictor is then reset to that sample (start state 0/0, so the first header has index 8 for a loud
        first sample).
      Core semantics it needed:
      - Circular addressing (ST18930 sheet): INI X0/X1 with K bit 7 set turns XRAM circular mode on, and X0
        then wraps between the last INI X0 value and X1 on post-increment/decrement (YRAM: J bit 7 of INI
        Y0/Y1). WFM0011A uses INI X1=#0C5, a ring X[36h]..X[45h].
      - ALU 10110 complements R and 11000 complements L, the reverse of how I read the OCR'd table
        ("COMPLEMENT A" next to 10110, with A = L as in ADDS = B + A/16). IMA needs ~accumulator (R) from
        10110; FastSpeech's OPDI 11000 L=X[016] only makes sense as ~L. Disassembled as COMR/COML.
      Still unknown: SVR bits 21-16 = 10h (written at the start and end of every handler), r0/r2 and r8.
      The DOS WO/WI programs are the same code as the Windows ones (WO/WI0006 = WFM0006A, WO/WI0007 =
      WFM0007A, WO/WI0200 = WFM0200A, main and init identical), so they pass the same tests. Distinct programs
      in the corpus: WFM0001A, 0006A, 0007A, 0011A, 0200A, 0201A (Win95), 0202A/0203A (same init).
      Creative ADPCM recording (WFM0200A vector 2, encoder at 0CBh) matches the Win95 driver's software
      encoder (WFM0200.ACV 2:1C18) over 60000 samples incl. full-scale square waves (st18test.py -rec), except
      where the driver's 16-bit difference overflows: it emits 7/F and moves its predictor by 1.75 steps
      (its own decoder moves 1.875), while the CSP saturates the difference and codes it normally. Each 802h
      word holds four codes, first in the high nibble of the low byte; 803h gets the same word. It needed:
      - Guess: OPIM loads the multiplier, M = L and N = its immediate taken unsigned. 717dfff0 (SGN L=[X1]
        R=A #fff0) is in the decoder (197h) and the encoder (0ECh). The decoder follows it with ADD(P,A)
        (199h), the encoder with ADD([X1],A) (0EEh); both must give pred +/- d, which only works if SGN
        ignores L and P = pred*FFF0h. So the CSP decoder has a leak, pred*(1-2^-12) + d (pred 63 then
        code 7: 125 where the ACV gives 126), and the playback reference now includes it. Unsigned N is
        what makes FFF0h = 1-2^-12; R->N loads stay signed (untested by these programs). 0202A's OPIM NOP
        L=[Y0] #4000 followed two instructions later by ADD(P,#4000) fits the same rule.
      - Saturation on overflow follows the true sign of the result (for R - L that is R's sign); the model had
        taken L's sign, which turned a large positive difference negative.
      - 63c00000 (SVR source 15, no destination) is a NOP: it pads before RTIs, before branches (three in a
        row in 0202A) and between multiplier loads and P reads.
      WFM0001A (program ID 1234h, "PCM wave effects for playback", driven through CSPMAN.DLL's
      CSPSETCONTROLPARAM/CSPGETVULEVEL) runs after its init chunk; st18test.py checks pass-through, VU and
      the mailbox protocol:
      - Vector 3: two DMA words (800h, 801h) and the two ADC words in; by default the DMA pair goes to
        804h/805h unchanged (matches). X[6] negative: the four inputs are multiplied by X[7..0Ah]
        (volume; with the unshifted-product rule 7FFFh gives x0.5, unconfirmed). X[18h] negative: ADC added.
        X[1] negative: QSound, two 46-tap FIRs (coefficients ERAM 084h-11Bh) per channel. Vector 2 copies
        the ADC to 802h/803h; X[0Ch..17h] = last/min/max per channel for ADC and output (VU, matches).
        When BE3 is clear, X[2..5] (if bit 13 is clear after LSL 2) point at four words copied into
        coefficient slots in ERAM 11Ch-12Bh (fading; not traced further).
      - Mailbox (vector 4; answers on vector 5, which sends E[1FEh]): 00LL latches LL in X[0], then AAHH
        (AA 01-7Fh) writes X[AA + E[1FFh]] = HHLL; D0xx reads X[xx + E[1FFh]] and clears it (VU peak
        reset), D000 shifts the answer down a byte; D2xx/D4xx/D6xx-D7xx read X/Y/ERAM; E000-E003 store
        17h/0/5/0Ah at E[1FFh] (bank offsets for the above), 80xx/81xx start/stop as in the other programs,
        AAxx only acknowledges.
      - Guess: SVR2 source r8 is T. The 00LL path stores it with 6600000c and it must be the mailbox word
        for writes to work (X write test); T is not a source in the first SVR bank.
      Open: the volume and FIR scale (does the multiplier really not shift, or do RINI r0/r2 set a fractional
      mode? WFM0001A writes r0=21D9FFh r2=0EF0FFh). CSPMAN.DLL only forwards (count, value, address bytes)
      lists from its callers (CSPSETCONTROLPARAM, CISASETEFFECTPARAM) to the VxD, and nothing in the Win
      3.1 or Win95 driver sets calls them (SB16SND.DRV imports only the WDV* wave functions); the values
      would come from a separate Creative effects applet, not in this corpus.
      Untested: stereo playback, FastSpeech 8/10 (0202A/0203A).
  C3. ST18932 interpreter: src/hardware/sb16_csp.cpp + include/sb16_csp.h (2026-12-06), a port of st18sim.py with
      all state in ST18932_State (plain data, for save states) and the card side behind ST18932_Bus (ERAM
      800h-FFFh, external conditions). Built into DOSBox-X but not used yet. src/tools/csp/st18cmp.py builds
      st18run.cpp against it and compares state and I/O after every instruction with the Python model on
      every program (init, setup mail, 300 ticks of random DMA/ADC): identical for WFM0200A, 0006A, 0007A,
      0011A, 0001A (QSound and volume on), and 1M instructions of 0201A/0202A/0203A. Change both models
      together and rerun st18cmp.py. Still to decide in C4: the clock (80 ns cycle; the programs only need to
      finish a handler per sample tick).
  C4. Done (2026-12-06): sblaster.cpp runs downloaded programs on the core; the CRC-32 match and native decoder
      are gone. 01h writes the code into the program RAM, checks the 16-bit byte sum, starts the program (mode
      70h) and answers 00h only if it wrote AAh to 808h. Mode 70h (04h or 0Eh 82h) loads the 512 words from the
      RAM bytes, Restart()s the core (data RAM kept) and runs to the idle loop. 05h a b and 0Eh 80h/81h put
      (b<<8)|a in 808h and run vector 4; 03h and 0Fh 80h/81h read the program's last 808h word. During DMA the
      mixer callback runs one tick per frame (CSP_Generate): vector 3, the program pulling DMA words at
      800h/801h (two bytes per word on 8-bit DMA, IRQ at the end of the block) and writing 804h/805h; or vector
      2 for recording with the ADC from gen_input, 802h (803h if stereo) written to DMA. ExtCond: BE3, BE5, BE6
      set, the rest clear. Budget 4096 instructions per tick, 1M at start-up, a warning once if exceeded. The
      clock is not modelled.
  C5. Verified: Windows 95 SB16.VXD downloads WFM0200A, the mailbox handshake matches (8111 -> 55h, then each
      command byte echoed), and Creative ADPCM playback matches the reference decode (1 kHz test file,
      correlation 0.998 after the mixer's resampling, gain 0.485 = mixer voice volume), also across a save
      and load. DOS (2026-12-06): src/tools/csp/csptest.c downloads WFM0001A (init, then main) through 01h,
      writes X[09h] and reads it back through the mailbox, plays 16-bit stereo DMA through the program and
      reads its VU min/max: all exact. The two-step read needs vector 5 on each host read of register 80h
      (sblaster.cpp CSP_MailRead; inferred: vector 4 acks with the command byte and leaves the value in
      E[1FEh], vector 5 sends it). Recording: the Windows 95 SB16 driver offers no CSP recording (waveInOpen
      returns WAVERR_BADFORMAT for Creative ADPCM and mu-law, with no CSP traffic), and no Creative DOS
      recording tool is in the corpus (DRV\CSP.SYS + CTWDSK.DRV would need a client). csptest -rec
      WI0200.CSP records 2 s of 16-bit mono DMA through the program: with recording source=1khz tone all
      22048 codes match st18test.ref_encode of the generated input (which is 500 Hz: gen_1khz_tone uses
      sin(pi*1000*n/rate), a pre-existing bug). Windows 95 playback of other formats: the driver uses the CSP
      only for Creative ADPCM; waveOutOpen refuses mu-law and A-law (WAVERR_BADFORMAT, no CSP traffic).
      Stereo Creative ADPCM (mailbox 8100h instead of 8111h) plays: left = high nibbles, right = low nibbles,
      each with its own predictor; with [mixer] rate=11025 and disable filtering=true the capture equals
      st18sim's output x mixer gain 0.501 (49 rms over the first 0.18 s; the error then grows with time, a
      slow clock drift between the SB channel and the mixer, so no longer stretch is sample exact). Still to
      test: IMA and A-law/mu-law playback (no driver uses them; DOS WO0006/WO0007 via csptest), QSound,
      8-bit DMA (how the CSP sees 8-bit DMA data is a guess: two bytes per word). Loading through registers
      82h/83h: see C6.
  C6. Homebrew tools (2026-12-06): src/tools/csp/st18asm.py assembles st18dis.py's syntax (plus labels,
      constants, .org/.word/.id) into the 01h byte stream; st18dis.py appends EXTRA= for bits its text omits,
      so disassemblies round trip (all 17 Creative chunks byte for byte, 200000 random words).
      examples/swap.s (channel swap, mailbox echo) runs from DOS under DOSBox-X via csptest.c, loaded through
      01h or through registers 82h/83h (csptest -r; mode 8Ch now resets the RAM index, as the DSP ROM's
      8Ch, 8Ah sequence needs). src/tools/csp/README.md documents the host interface, the program's view
      and every instruction form as modelled. st18asm.py also takes lowercase shorthands (ld, ldi, st, add,
      ptr, jmp, call, ret, jif, rti, idle, ...), one instruction each (examples/swap2.s). Next for homebrew:
      more shorthands if people ask (pointer-indexed moves, multiply-accumulate, loops), and real-hardware
      checks of the guessed parts (P scaling, unsigned immediate
      N, SVR mid, RINI, vector 5 on host reads, 8-bit DMA). Short transfers: CheckDMAEnd's END_DMA_Event
      (timed with dma.rate) ends in GenerateDMASound, which returns while the CSP owns the DMA, so the IRQ
      comes only from the program reading the last word (no early or double IRQ). Speed: WFM0001A with
      QSound on takes ~207 instructions per frame; the C++ core runs 44100 frames (9M instructions) in 0.2 s,
      so 44.1 kHz QSound costs at most ~20% of a host core.
- Save states during CSP playback (Windows 95, 2026-12-07): the CSP output is correct across a save and load.
  The "DMA ended when previous IRQ had not yet been acked" halt seen after a load is a test artifact: CT20S.WAV
  is 20 s and the test player gives up after 15 s (position 82734 = 15 s x 5512 bytes/s, same without any
  save/load); the driver stops acking IRQs when Windows shuts down. Earlier: one of four tests gave a wrong
  level after the load, not reproduced.

## Sound Blaster ISA Plug & Play

- Dump the ISA PnP data of a real Sound Blaster AWE32 PnP and AWE64 card (the
  user has both; a Sound Blaster 32 PnP too if one turns up; doslib-ai `hw/isapnp` DUMP.EXE in a DOS machine, which writes
  PNPISAEN.TXT and PNPISAnn.BIN/.TXT). The resource data of sbtype=awe32 and
  sbtype=awe64 (`SB16_PnP` in `src/hardware/sblaster.cpp`) comes from driver
  ID lists, not real cards: card IDs CTL0039 / CTL009D, Audio CTL0031 /
  CTL0042 with the ViBRA's resource choices, WaveTable CTL0021 / CTL0022
  (EMU8000 at 620h/A20h/E20h), Game CTL7002 / CTL7005, and a 512-byte
  resource area. Match the IDs, identifier strings, dependent functions,
  logical devices (some AWE32s also have IDE or StereoEnhance) and the
  resource area size to the dumps. Creative used several card IDs for each
  (AWE64: CTL009D, CTL00C1, CTL00C3, ...; AWE64 Gold: CTL009E, CTL00B2).
  sbtype=awe64gold uses CTL009E, Audio CTL0044, WaveTable CTL0023 and the
  AWE64's game port ID CTL7005 (a guess); dump a Gold too if one is at hand.
  sbtype=sb16vibra16s is the ViBRA16C's resource data and DSP behaviour
  (version 4.13, the vibra flag) under CTL0051 and the name "Creative
  ViBRA16S PnP"; dump a real ViBRA16S if one is at hand, its resources and
  DSP version may differ.
  sbtype=sb16pnp uses CTL0024 (CTL0024-CTL002C were all SB16 PnP cards),
  Audio CTL0031, Game CTL7001 and DSP 4.13 (not measured), with the ViBRA's
  256-byte resource area; dump a real SB16 PnP too if one is at hand.
  sbtype=sb32
  uses CTL009F, Audio CTL0041, WaveTable CTL0021 and the AWE32's game port ID
  CTL7002 (a guess).
- Also check on the real cards: the DSP version (sbtype=awe32 reports 4.12,
  awe64 4.16, sb32 4.13 (not measured)) and the AWE64's on-board RAM (the emu8k memsize default is
  512 KB).
- While the cards are in the machine, check whether mixer registers 80h/81h
  (IRQ/DMA select) can still be written on them, as they can here for
  sbtype=awe32 (the ViBRA ignores such writes).
- Reference: a real Creative ViBRA16C PnP dump is in `~/doc/pnpdump`. Its
  PNPISA01.BIN is byte-identical to sbtype=sb16vibra's (checked 2026-12-06).
  The TXT decode in that archive comes from an older DUMP.EXE that misreads
  the IRQ descriptors (tag 22h has no information byte, so high-true edge).
- [x] Full duplex, 2026-12-30: worked out from the Windows 98 driver (SB16.VXD, port trace and code): two auto-init transfers
  at once, `Cxh` on the 8-bit DMA channel and `Bxh` on the 16-bit one, always of different sizes, with one sampling rate.
  Mixer 82h tells the interrupts apart. The description is at `SB16_Duplex` in sblaster.cpp. Test: `src/tools/sbduplex`,
  also run with the Windows 98 driver in six combinations. The driver of the first Windows 95 has no full duplex.
  - Not known, a real card would tell: what bit 0 and 1 of DSP register 5 do (`0Eh 05h`, the driver sets both after every
    reset), what the card does if the two rates differ (here each has its own), and whether it also halts one direction
    if its interrupt is not acknowledged (here as with one transfer).
  - Not emulated: registers 08h and 10h, bit 1 (another way of the driver to stop one of the two), and mixer register
    94h, with which some chip with two 8-bit DMA channels (not identified) selects the sizes.

# Ensoniq AudioPCI emulation

User request: https://github.com/joncampbell123/dosbox-x/issues/6838

- Stage 1 done (src/hardware/audiopci.cpp, [audiopci] type=es1370, test
  src/tools/audiopci/apcitest.py): the ES1370's PCI configuration space
  (1274h:5000h, class 040100h, subsystem 4942h/4C4Ch, I/O BAR0 at iobase,
  INTA# straight to the configured IRQ in 3Ch), the control/status, UART,
  memory page, codec write and serial interface registers, the frame
  registers in the internal memory pages 0Ch/0Dh, DAC1 (WTSRSEL rate) and
  DAC2 (1411200 / (PCLKDIV + 2) Hz) bus master playback in 8/16 bit
  mono/stereo with loop/stop mode, pause, sample counters and interrupts,
  the ADC recording silence at the DAC2 rate, and MIDI out.
- Stage 2 done (5b08f3f3c): the legacy event capture (18h, as in the
  ES1371 document) of the Sound Blaster, AdLib, Soundscape base, codec,
  PIC and DMA controller ports with SERR# (NMI), through an I/O snoop hook;
  the NMI comes right after the I/O instruction on all cores. APINIT 2.37
  loads under ems=emm386 and its Sound Blaster works: DSP reset/version,
  AdLib detection, 8 bit DMA playback ending with IRQ 5
  (apcitest.py --driver ~/emu/win311/ES1370, sbtest.c). Findings from
  AUDIOPCI.BIN: its NMI handler is 32 bit protected mode code put in the
  memory manager's IDT; it reads 18h, dispatches on event and address
  bits/direction through a table at file offset 24B8h, emulates a read by
  changing the saved AL and takes a write's value from the saved AL. It
  delivers the virtual Sound Blaster IRQ by capturing the PICs and
  waiting for a nonspecific EOI (AL=20h to port 20h) with no ISR bit set,
  then builds an interrupt frame on the V86 stack. Open:
  - Tested through the TSR as well: auto-init DMA, the MPU-401 (reset and
    UART mode acknowledged, a MIDI note plays on the wavetable) and an OPL
    note (played by the wavetable synthesizer). Not yet: recording, games
    (with core=auto/dynamic), APTEST.EXE/APMIXER.EXE.
  - ES1370: the PCI command register's SERR# enable (bit 8) is not checked
    (the ES1370 has SERR_DISABLE; the ES1371/ES1373 use bit 8). HIB, JFAST
    and the IRQ (instead of SERR#) routing of legacy events are not
    emulated.
  - AK4531 mixer done, 2026-12-30, after the AK4531A data sheet (M0003-E, found at dtsheet.com): DAC1 is its FM DAC, DAC2 its
    voice DAC. Volumes, mutes and switches of both, microphone and line for the ADC, reset and power down. Test:
    `apcitest.py --mixer`. A program that does not set up the mixer is silent, as after a reset of the chip; the DOS driver
    2.37 and the Windows driver set it up. The Windows driver always has the 30 dB microphone amplifier on, so the
    recording source is taken as 30 dB below line level at that input. The ADC can record both DACs
    (`apcitest.py --loop`). Not emulated: mono out, the clock selection (17h).
  - MIDI in (UART receive, RXRDY/RXINT, the UART FIFO pages 0Eh/0Fh),
    the joystick enable, XCTL0/XCTL1, MPEG/I2S input (M_CB, M_SBB),
    DAC_SYNC, P2_ST_INC/P2_END_INC, the CCB (PCI abort) interrupt, the 64
    byte cache prefetch timing (samples are read when the mixer needs
    them), CSTAT/CBUSY/CWRIP (never busy). Save states are done (optional
    component "AudioPCI").
  - The interrupt is raised as the mixer produces samples (about 1 ms
    granularity), not per sample.
  - The IRQ is fixed. A PCI interrupt router ($PIR table, PIIX PIRQ registers)
    is not needed, see "The PIRQ registers of the bridge".
  - Windows 95 driver tested (57beace7b, src/tools/audiopci/w95test.py
    --image ~/emu/win95/hdd --package ~/emu/win95/ref/pci_1370.exe): it
    installs without questions, lists AudioPCI Wave Out, MIDI Synth, MIDI
    Out and a mixer, and the wave (440/880 Hz, 2 s) and MIDI synth plays.
    Each restart after Windows installs new hardware hangs at "Please wait
    while your computer shuts down" (the configuration is saved by then;
    the runner boots again). Not looked into: the hang, the Soundscape/Sound
    Blaster emulation in DOS boxes, recording, ENSMIX32.
- ES1371/ES1373 done (afdcd5180, [audiopci] type=es1371/es1373): PCI
  1274h:1371h rev 02h/04h, subsystem 1274h/1371h (ES1373: writable with
  config 40h = EAh), PM capability at DCh, the ES1371 control/status
  layouts, the sample rate converter RAM (10h) with DAC rates VF * 3000 /
  32768, ADC rate 48000 * N * 32768 / VF and the playback volumes, output
  at 48 kHz (linear interpolation, the chip has an FIR filter), the AC'97
  codec (14h) as an AK4540 with master/PCM out volume and mute applied,
  the ES1373 SRC bypass bits and 1Ch channel status. Tested with aptest
  (rates set as Linux's es1371 driver does) and apcitest.py --savestate
  (save/load mid-playback, all three types). Open:
  - ES1371 drivers tested: Windows 2000 and XP (their own), Linux 6.18. The
    state bits of the sample rate converter that Linux waits for (a79541280)
    make no difference to Windows 2000 (2026-12-29). Not tested: Creative's
    DOS driver (not in ~/emu), any driver with type=es1373.
  - The SRC's TRUNC_START/accumulator words (the converter's internal
    state) are not updated in the RAM; AC'97 register reads other than the
    kept values (e.g. 3D, tone, other mixer inputs) have no effect on the
    output; the S/PDIF output, GPIO interrupts, power state interrupts
    (PDLEV vs PMCSR), SYNC_RES/warm reset and the ES1373 RECEN_B are not
    emulated. The record volume (6Ch/6Dh) is not applied (the ADC records
    silence).
- It is not a Sound Blaster card and must not become one of the sbtype
  options. Its Sound Blaster, OPL-FM and MPU-401 compatibility under DOS is
  done by Ensoniq's TSR: the chip's legacy subsystem traps accesses to the
  Sound Blaster registers and signals them with an IRQ or SERR (NMI) on the
  PCI bus, and the TSR emulates the card in software, also for the legacy
  DMA. Emulate the trapping hardware, not the Sound Blaster.
- Documentation: ~/doc/ensonigaudiopci (ES1370 preliminary spec
  1997-01-17, ES1371 spec 1997-10-01, ES1373 preliminary spec).
- DOS drivers for testing: ~/emu/win311/ES1370 (read only; copy them).
  AUTOEXEC.BAT sets SNDSCAPE= and BLASTER=A220 I5 D1 T2 and runs
  APINIT.COM, which loads AUDIOPCI.BIN; SNDSCAPE.INI configures the
  Soundscape-compatible ports (330h, 534h, SB 220h, IRQ 5, DMA 1) and the
  wavetable file DEFAULT.ECW. APTEST.EXE and APMIXER.EXE can exercise the
  card. The TSR needs EMM386: set emm=emm386 and "emm386 startup
  active=true" in the configuration.
- Windows 95 drivers (Vogons driver library): ~/emu/win95/ref/pci_1370.exe
  (InstallShield package; 7z lists and extracts it) and EAPCIDOS.zip (the
  same DOS drivers as above), packed for the Windows 95 guest as
  ~/emu/win95/es1370.iso. Its eapci95.inf (1997-05-22) matches
  PCI\VEN_1274&DEV_5000 ("ENSONIQ AudioPCI", the ES1370) and
  PCI\VEN_5145&DEV_3031 (an earlier "Concert PCI board" ID), and adds a
  VIRTUAL\SSC-Legacy device for the Soundscape/Sound Blaster emulation
  (eapci.vxd, eapci95.drv). Use VEN_1274&DEV_5000 for the ES1370.
- Windows 98 and 98 SE (~/emu/win98, both CDs' CAB INF files checked) have
  no driver for the card: install the Windows 95 driver there too.

# PC-98 network card (Melco LGY-98)

- [x] The [ne2000] card is a Melco LGY-98 in PC-98 mode (src/hardware/ne2000.cpp).
  Tests: src/tools/nettest.py and src/tools/ipxtest/ipxtest.py with --server pc98
  --client pc98.
- There is no public documentation. The ports come from the emulations of NP2kai
  (network/lgy98.c) and MAME (bus/pc98_cbus/lgy98.cpp) and the ne2k_cbus driver of
  the Linux PC-9800 patches. The EEPROM is a 93C46. Word 6 selects the interrupt;
  the words for the base address and the rest are not known.
- [ ] Not tested with Melco's own software: LGYSETUP.EXE, the packet, ODI and NDIS
  drivers, and the Windows drivers (Buffalo's "LGY-98 utility" 3.03, lgy98_.exe,
  which asks to accept a license). LGYSETUP.EXE would show the EEPROM layout.
- [x] src/tools/nettest.py --irq 5 --server pc98 --client pc98 card failed in 1 of 5 to 1 of
  10 runs. It was ETHNET, not the card: the first frame went out before the server was told
  that the link is up, so the other card still had no carrier when the program there answered.
- [x] The same command with ndis failed in about 1 of 20 runs: "packets lost in a burst" (10
  frames of 1000 bytes). The transmit event of the NDIS and ODI drivers found itself 1e-13 ms
  early and waited for the rest again and again, while the time stood still (all machines).
- [ ] Changing the interrupt in the EEPROM takes effect at the next reset of the
  machine. Not tested. It is not saved when DOSBox-X ends.

# Windows 10 Setup

- [x] The CD of Windows 10 22H2 (32-bit) seemed not to boot (user, 2026-12-26, core=kvm, cputype=opteron). It did, but
  its boot manager loads boot.wim (509 MB) through INT 13h with a black text screen, also in QEMU. That took 20 s,
  because these reads waited at the hard drive data rate also with `cd-rom instant mode=true`. Now 3 s, and Setup is
  there after about 30 s. Windows Vista, 7 and 8.1 boot from their CDs as well.
- [x] Installed (32-bit Pro, core=kvm, cputype=opteron, memsize=4000, acpi=2.0, HD Audio, OHCI with the tablet, no
  network, no product key), in about 20 minutes: desktop, shutdown with power off, start from the hard disk. No driver
  for the Voodoo card and AC'97. Before there was SMBIOS, it stopped after the first restart with "could not configure
  Windows to run on this computer's hardware": RdpSysPrepRestoreOnline of tssysprep.dll takes the ID of the machine from
  the SMBIOS tables, and reads past its buffer if GetSystemFirmwareTable() returns 0 (setuperr.log: 0xc0000005).
- SMBIOS 2.4 tables, BuildSMBIOSTable() in bios.cpp, option `smbios`. To check them: MEMDUMPBIN F000:0 10000 in the
  debugger, put 960 KB of zeros before it, `dmidecode -d file`. Linux 6.18 reads them too.
- [x] Sound and network in Windows 10 (2026-12-28, the same installation, core=kvm), with its own drivers. [ne2000] card
  type=rtl8139 (the only one of our cards that it has a driver for): 20 MB in each direction over TCP twice without a wrong
  byte, 6 to 7.5 MB/s, 20 of 20 pings with 20000 bytes, no errors in netstat. [hdaudio] type=ich6: 20 s of playback are the
  same as the wave file except for the first 10 ms, 5 s of recording at the same time without breaks.
- [x] The same disk on the dynamic core (dynamic_x86, 2026-12-28): works, but slowly. cycles=max: no desktop after 22
  and after 19:48 minutes. cycles=fixed 400000: 12:44 and 14:10 minutes (KVM about 1 minute). Network (with the 256 MB
  cache below): no wrong byte, 1.4 to 3.7 MB/s, 20 of 20 large pings. Playback (32 MB) the same as the file except for
  one gap of 23 ms when the recording stopped. Two causes:
  - [x] The code cache of 32 MB was far too small: in 7:40 minutes 69 million blocks were translated, nearly all of them
    pushed out others; 30% of the time in translated code, about 60% translating. Now 256 MB (CACHE_LARGE_FACTOR) for
    guests with more than 256 MB of memory on 64-bit hosts: desktop after 7:38 and 8:09 minutes instead of 12:44 and
    14:10, 11 million blocks, up to about 350 MB more memory of the host. Doom, Quake and Windows 98 (128 and 300 MB):
    no difference.
  - [x] dynamic_rec: the same on x86-64 hosts. Desktop after 6:33 instead of 7:52 minutes, started together. Four sizes
    together before that: 32 MB 8:34, 64 MB 8:20, 96 MB 7:46, 256 MB 7:36; blocks translated 102, 54, 36 and 11 million;
    time spent translating 17%, 9%, 6% and 2%. Doom, Quake and Windows 98 (128 and 300 MB): no difference.
  - [x] Restarts before the desktop, found on 2026-12-28 on both dynamic cores, on x86-64 and on the M1: blue screens
    PAGE_FAULT_IN_NONPAGED_AREA (50h). The memory compression of Windows makes a read-only page writable and writes to
    it at once, and the TLB still had the old entry. Now ExceptionPageHandler (paging.cpp) reads the page tables again
    first, as the CPU does (0bf8a1e14, test: TLBUP). From the start to power-off, 1500 MB, cycles=fixed 400000, all with
    0 restarts: dynamic_x86 15:28, dynamic_rec 17:16 minutes, on the M1 15:04 (32 MB cache). To find such dumps when
    Windows has not written MEMORY.DMP yet: look for PAGEDUMP in the page file.
  - [ ] First Encounters, the reason for the old check (word writes only), has not been tried with this.
  - [x] dynamic_rec on ARM64 hosts: 64 MB (CACHE_LARGE_FACTOR 2). Not more, for the branches reach 128 MB for the cache
    and the helper functions together: on the M1 they take 88 MB with it. From the start to power-off 13:23 instead of
    15:04 minutes, started together, one pair of runs. 392 CPU tests with 16 and 300 MB give the same results. ARM64
    hosts with Linux and Windows are not tested. Other 64-bit hosts keep 32 MB (PowerPC branches reach 32 MB).
  - [ ] 256 MB is still too small for Windows 10: 95% of the blocks were pushed out, and the 16384 code pages ran out
    too. Smaller blocks would help more than a larger cache: a block had 1115 bytes on average for 5 instructions (16
    bytes) of the guest, and 62% of that hardly ever runs (3 memory accesses per block, each with all of it):
    - [x] One check and one exit for page faults and other exceptions of a memory access (dyn_check_mem_exception_al):
      about 990 bytes, desktop after 6:55 instead of 7:26 minutes, started together.
    - [x] One slow path for the limit check and the access (dyn_access_*): 761 bytes, desktop after 5:44 instead of 6:54
      minutes, started together. Doom 957 -> 740 bytes. Video memory has no TLB pointer and always takes this path:
      without the quick compare at the start of dyn_access_limit_faults Doom was 2% slower.
    - [x] The direct writes to code pages as shared routines, one for each combination of registers
      (dyn_codepage_write_shared): 687 bytes, desktop after 5:28 instead of 5:50 minutes, started together. Doom 671
      bytes, Doom and Quake as fast as before. A loop that writes nearly only to its own page is 7% slower for the call
      (without direct writes a similar loop took 80% more host cycles, e1011c010).
    - [ ] What is left in a block of Windows 10: exits 104 bytes, slow path 134, access 122, limit check 93,
      instructions 59, start and end 108, stack address 47.
  - [x] cycles=max is much slower than cycles=fixed 400000 here: desktop after 15:13 and 15:07 minutes instead of 8:09
    (256 MB cache). Left as it is (2026-12-28). While Windows starts it mostly runs new code, and then about 70000
    cycles are all the host can do; the 360000 are only for code that is already translated. The cut to a third in
    increaseticks() never happened. The other immediate cut did, 3.6 times per second: after a step of more than 15 ms
    (`ticksAdded > 15`) the cycles go down at once by 12% or more, and up only every 250 ms.
    - Without any immediate cut: 10:40 minutes. But on a busy host Doom and Quake then lose 1.1 to 1.9 s in 20 s in
      steps of more than 20 ms, instead of 0.1 to 0.3 s (cores normal, dynamic_x86, kvm; Quake on kvm about 2 s either
      way). On an idle host no difference.
    - Cut only if the step also took longer than the time that it emulated: games as before, but Windows 10 needs 15:45,
      just as many cuts. Only if that happens twice in a row: 13:08, and the games lose 0.3 to 0.6 s.
    - The rest is probably no fault: with fixed cycles the clock of the guest runs slower than real time, so Windows
      does less of its regular work until the desktop is there (about 72 G cycles, estimated, instead of 105 G). Use
      fixed cycles for Windows 10 on the dynamic core.
- [ ] Not tested: 64-bit Windows 10, the other CPU cores, updates, a real network.
- [x] Windows 11 25H2 (64-bit only) did not boot (user, 2026-12-27). Its kernel looks for CMPXCHG16B, LAHF/SAHF in 64-bit
  mode and SSE4.2 in CPUID and uses POPCNT without looking, which the Opteron does not have (triple fault after the logo).
  New: cputype=core_i7, the first Core i7 (Nehalem). It has no AVX, and AMD's CPUs with SSE4.2 do. Setup starts with
  core=kvm (memsize=2000 to 4096, acpi=2.0).
  - 5C HAL_INITIALIZATION_FAILED (110, 5250631, 14, C0000001), with the logo on the screen: the fourth number is a problem
    code of the HAL's timers, 14h: no clock source (HalpTimerSelectRoles). It does not use the PIT and the RTC. It takes
    the timer of the local APIC if CPUID leaf 6 EAX bit 2 (ARAT) says that it never stops, or an HPET. The real first
    Core i7 has an HPET and no ARAT, ours the other way round.
  - Method: the debugger over mcp_server, `EXEC MEMDUMPBIN 0:address length FILE` with 64-bit addresses; the names of the
    functions from the .pdb of ntoskrnl.exe (Microsoft's symbol server; the kernel is in sources/boot.wim, image 2).
- [ ] Windows 11 Setup then refuses the PC: "The processor needs to have two or more cores", "The PC must support TPM 2.0",
  "The PC must support Secure Boot" (that means UEFI). It does not complain about the CPU type itself and 4 GB of RAM; the
  disk was not checked, there was none. DOSBox-X has none of the three. Not tested: the installed system.
- [x] core_i7 on the emulated cores: SSE3, SSSE3, SSE4.1, SSE4.2, POPCNT, CMPXCHG16B, RDTSCP, LAHF/SAHF in 64-bit mode,
  FISTTP. sse4.cpp and sse_fp.cpp have the arithmetic, core_normal/prefix_0f_sse4.h and prefix_0f_mmx.h the instructions
  for all interpreters, Sse4() in core_long/dyn_translate.h emits them for a host that has them (x86-64-v2). The 32-bit
  dynamic cores leave them to the normal core. Tests: SSE4 and LONG4 in src/tools/cputest, the same as under KVM.
  - The interpreter runs CMPXCHG16B, RDTSCP and the SSSE3 instructions with MMX registers, also in the dynamic core.
- [x] core_i7 with 64-bit Linux (6.14, Ubuntu's kernel, own init with glibc's SSE4.2 string functions): boots on the
  dynamic core and on KVM, all results of the programs are the same.
- [x] Windows 11 25H2 on the dynamic core (core=dynamic_x86, memsize=3000, acpi=2.0): Setup is at its first page, the
  language settings, after 200 seconds. Not tested further, and not with the interpreters, which are too slow for it.
- [ ] core_i7 is not tested on an Intel host.
- [x] HPET (2026-12-29), option `hpet` in [dosbox], off by default (user): src/hardware/hpet.cpp, as in Intel's ICH. ACPI
  table, device PNP0103, legacy replacement for IRQ 0 and 8, pins 20 to 23 of the I/O APIC, save states. No FSB
  interrupts. Specification: IA-PC HPET 1.0a (Intel).
  - Tests: src/tools/hpettest on all cores, with and without APIC. Linux 6.18 with clocksource=hpet: 10 s of the RTC are 10.00 s.
    Windows 10: device without an error, clock right. Setup of Windows 7 and of 64-bit Vista starts. XP and 11 not tested.
  - Windows 10 (core=kvm, opteron) has its desktop after 56 instead of 68 s, twice: its timer interrupts come from the HPET,
    and it no longer reads register C of the RTC for each (370000 reads). QueryPerformanceCounter() takes 12 to 20 us with
    the HPET or the ACPI timer, and 0.03 us with cputype=core_i7, whose time stamp counter it uses.
- [x] src/tools/nettest.py --core kvm failed now and then with "time to send" of rtl8139test: it used 20000 cycles, which are
  20 us of guest time per millisecond on KVM, 2% of a CPU. It uses 300000 there since 2026-12-29 (0 of 5 runs failed, 3 of 7
  before, and 0 of 8 with cycles=max).
  - [ ] "packets lost in a burst" of oditest and ndistest came in 3 of 16 of those runs, then not in 60 runs of the two tests
    alone (30 with 20000 cycles) nor in 32 of all five. The queue of the NDIS driver (32 packets) is not the reason, 10 are
    sent. Perhaps the other side was too slow with 20000 cycles.
- [x] Linux on core=kvm measured its TSC too slow at the start when it printed little (`quiet`): 0.4 to 2.1 GHz on a host
  with 4 GHz (6.18 i386, all starts), and its clock was too fast then, once 4.5 times. Fixed 2026-12-29, see "TSC" in
  KVM-TODO.md: 3992 MHz in 12 of 12 starts, pentium_iii and opteron, cycles=max and fixed 100000.
- [x] More than 3840 MB of RAM: HD Audio, SATA, USB and RTL8139 have their registers at F0000000h to F012xxxxh, where there
  was RAM then (up to F8000000h). 64-bit Vista stopped with C000021A, Windows 11 restarted again and again. They move to
  FE8xxxxxh and up in that case (MEM_DeviceBaseOutsideRAM()). RAM above 4 GB needs `memory file`.
- [x] SMBIOS (2026-12-29): clock speed of the CPU (DSP0134 does not allow an unknown one), mainboard and the devices on it.
  The speed is the usual one of the CPU type, not the cycles. No slots: the devices are all listed as part of the board,
  so none are needed. The K6 and K6-2 had the family codes of the K5 and K6. Checked with dmidecode (12 CPU types, PCI and
  ISA devices, after a restart), Linux 6.18 and Windows 10 (wmic). Windows measures the speed of the CPU itself.

# RTL8139 network card

- [x] [ne2000] card type=rtl8139 (user, 2026-12-26): Realtek RTL8139C, src/hardware/rtl8139.cpp. ne2000.cpp keeps the
  connection to the backends, the IPX tunnel and what the network drivers of the DOS kernel use.
  Data sheet: https://people.freebsd.org/~wpaul/RealTek/spec-8139c(160).pdf (RTL8139C(L), revision 1.6). It calls bits 10
  and 11 of CSCR reserved; the driver of Linux needs them to see that the link has changed.
  Tests: src/tools/rtl8139test on all cores, src/tools/nettest.py, Linux 6.18 (8139too, 64-bit) and 64-bit Windows Vista
  SP1 (its own driver, 5.640.630.2006) with core=kvm: 20 MB in each direction over TCP without a wrong byte, 6 to 8 MB/s.
- DOSBox-X looks for packets once in a millisecond, so they come in groups. The card has a queue that lets them arrive
  one after the other at the speed of the link, otherwise the receive ring of the guest runs over.
- [x] Windows 2000 (its own driver from 1999; no ACPI, `bios date=12/31/99`, `pci isa bridge=piix4`): found by itself,
  20 MB in each direction without a wrong byte on KVM, dynamic_x86 and normal, clean shutdown. Its receive ring has only
  16 KB, and on dynamic_x86 it needs 0.5 ms for a frame that takes 0.12 ms on the wire: 13 of 20 pings with 20000 bytes
  were lost. Now a frame waits up to 50 ms for room in the ring, and the interrupt is repeated (Linux stops after 64
  frames and counts on it): 40 of 40, and Linux has no errors any more (before up to 110 lost frames in 20 MB).
- An installation of Windows 2000 without PCI bus gets it without a new Setup: expand pci.sys, pciide.sys, intelide.sys
  and pciidex.sys from driver.cab, set the Start value of pci, pciide and intelide to 0, and add *PNP0A03, PCI#CC_0601,
  PCI#CC_0101, PCI#VEN_8086&DEV_7110/7111 and Primary/Secondary_IDE_Channel to CriticalDeviceDatabase. Otherwise 7Bh.
- [x] Windows 10 22H2 (32-bit): see "Windows 10 Setup".
- [x] Windows ME (its own driver, dynamic_x86, 2026-12-28): found by itself, two restarts. Two machines connected with
  ETHNET, two runs: 20 MB in each direction over TCP without a wrong byte, 40 of 40 pings with 20000 bytes, no errors in
  netstat, 700 to 750 KB/s. A log of the frames shows no repeated ones and 2.3 ms from one machine to the other; 60% of
  the time are pauses of about 170 ms after the last frame of each third 64 KB block, where Windows holds back its
  acknowledgement (delayed ACK). On core=kvm one of the two stopped with 0E in KERNEL32 during the setup, as Windows 9x
  without patcher9x does there (KVM-TODO.md); not examined.
- [ ] Not tested: Windows XP (no installed copy at hand), pcap and slirp. Windows 98 SE brings no driver for it.
- [x] Linux (core=kvm, cputype=opteron, cycles=max) measured its TSC much too fast at the start ("Fast TSC calibration
  using PIT", 18 to 22 GHz on a host with 4 GHz, in 10 of 12 starts on an idle host). See "RDTSC" in KVM-TODO.md.
- Not emulated: early interrupts, wake-up, boot ROM, flow control, C+ mode (that is the RTL8139C+, revision 20h).

# AC'97 audio (Intel ICH) emulation

- [x] Emulate the AC'97 audio of a PC chipset for Windows XP and Vista, which come
  with a driver for it: src/hardware/ac97.cpp, [ac97] type=ich, the audio function
  of the Intel 82801AA (PCI 8086h:2415h). Test: src/tools/ac97test.
  Tested on 2026-12-24 with the drivers of Windows XP SP3 (in the graphical part
  of Setup) and Windows Vista (installed), KVM core: playback at 11025, 22050,
  44100 and 48000 Hz without breaks (mixer capture), recording at 22050 and
  44100 Hz. For such checks capture the mixer output (Capture menu, "Record audio
  to WAV"): SDL's disk audio driver loses or repeats samples.
- Documentation: Intel 290655-003 (82801AA/82801AB data sheet) and 298028-001
  (AC'97 Programmer's Reference Manual), at
  https://sunsite.icm.edu.pl/Linux/alsa/manuals/intel/. The ICH4 is described in
  ~/decomp/decomp-doc/hardware/chipsets/intel-ich4.md.
- Not emulated: the modem function, a secondary codec, the four and six channel
  output and the memory mapped registers of the later ICHs, the codec's analog
  inputs in the output (monitoring), its headphone and S/PDIF outputs.
- [x] Recordings at another rate than 48000 Hz had noise 28 dB below a tone (a79541280). Tested on 2026-12-29 with Linux 6.18
  and the driver that Windows 2000 brings (wdma_int.inf), old and new code: now -90 dB, -64 dB during a playback of
  another rate. Not tested since then: Windows XP and Vista, a real microphone.
- Ideas: an ICH4 type (8086h:24C5h) with six channels and S/PDIF; drivers for
  Windows 98 (Intel's own, not on its CD) and DOS are not tested.

# SATA AHCI emulation

- [x] Emulate a SATA AHCI host controller on the PCI bus, and let IMGMOUNT attach hard disks and
  CD-ROM drives to it (user, 2026-12-25): src/hardware/ahci.cpp, [sata] type=ich9, the controller of
  the Intel ICH9 (PCI 8086h:2922h, slot 10); IMGMOUNT -sata <port>, or :sata:<port> as the device. The
  drives are those of ide.cpp (IDE_SATA_*(), include/ahci.h), each port is an internal IDE controller
  as for SCSI. Written with the AHCI 1.3 and SATA 2.5 specifications. Test: src/tools/ahcitest.
  Tested on 2026-12-25:
  - ahcitest on the cores normal, full, dynamic_x86, dynamic_rec and kvm, also with a save state
    during queued reads, in the same and in another process.
  - Linux 6.18 (i386, ahci driver) on normal, dynamic_x86, dynamic_rec and kvm: 12 processes with
    queued reads and writes, the CD-ROM, a failing ATAPI command.
  - Windows 7 on kvm: installs its driver ("Standard AHCI 1.0 Serial ATA Controller") when the disk is
    on IDE, then boots from SATA alone; files copied from the CD-ROM and compared; a save state during
    copying, loaded in a new process; restart; Setup starts from the SATA CD-ROM.
  - A save state attaches the images again after the controller is restored. That is no hot plug:
    AHCI::DriveChanged() ignores it, AHCI_StateLoaded() compares at the end.
- [ ] SATA, left:
  - Windows XP and 2000 with the chipset maker's driver (F6 in Setup), Vista: not tested. A whole
    installation of Windows 7 on a SATA disk: not tested.
  - DOS drivers for AHCI CD-ROM drives: not tested. INT 13h and MSCDEX are DOSBox-X's own.
  - Not emulated: IDE mode of the chip, index/data pair, link power management, port multipliers,
    command completion coalescing, more than one MSI message.
- [x] SATA: message signaled interrupts, 2026-12-31, 19a2a4562. APIC_MSI() in apic.cpp takes them, for other devices too.
  - Linux 6.18 (kvm, dynamic_x86) and Windows 10 22H2 Setup (kvm) use them, 64-bit Vista Setup does not. `ahcitest.py --msi` on normal, both dynamic cores and kvm, save states, also
    one from before.
  - Linux on kvm, reads of 4 KB with `hard disk instant mode=true`: 201 us instead of 226 us, with 16 programs 230 us instead
    of 252 us (3 runs each, in turn). One MMIO exit less for each interrupt. With the simulated seek time (21 ms) there is
    no difference. HD Audio, xHCI and the others have no MSI: worth it only with a similar gain.
  - Windows 10 22H2 (32-bit) installed on a SATA disk from a SATA DVD, kvm, core_i7, acpi=6.0, 2026-12-31: three times with
    MSI, twice with the version before, up to the first-use questions (not answered, so no desktop). On three of them 3.5 GB
    copied from the DVD and again on the disk while 500 MB were read from the DVD: checksums right, nothing from storahci,
    disk or ntfs in the event log, clean shutdown and file system. One of them started again from the disk.
- [ ] One of nine runs of that Setup (1 of 6 with MSI, 0 of 3 without) stood still for ten minutes: dism.exe took 640 s, in
  the others that were looked at 6 s, 501 s of them to load the registry hive COMPONENTS (cbs.log). The CPU was busy (72%),
  hardly any disk access, no new program started for some minutes; then it went on as usual. Cause not known. It was the
  only run without mcp_server. Windows takes the RTC as its clock there: 12.3 million writes to port 70h in that run, 7.6 to
  7.8 million in two others. If it comes back: look at the guest's EIP and the rate of the RTC interrupts.
- [x] Linux on kvm marks its TSC unstable during these reads (6.18 i386, cputype=pentium_iii, with and without MSI, with
  `hard disk instant mode=true`): looked into on 2026-12-31, left as it is. No wrong data; it reads the slower ACPI timer
  then, and small reads take up to three times as long. Way around it: the kernel option `tsc=reliable`.
  - Cause: Linux allows about 0.5 ms between the TSC and the ACPI timer in half a second. Each read is about 25 us of work of
    the device, not charged to the guest (`KVM_KeepUp()` leaves out gaps of 10 us and more). `KVM_FollowTSC()` holds the TSC
    back for them, but a few us too little each time: it reads the host's TSC before its ioctls, and skips less than 20 us.
    With 900 such gaps in 100 ms the TSC gets 10 to 20 ms ahead of the emulated time, at times more.
  - Tried: also corrections below 20 us when it is more than 0.3 ms off, the host's TSC read right before the offset is set,
    and the slice timer armed before that. Unstable in 6 of 50 runs instead of 16 of 50. Windows 98 (about 30 starts each)
    and Quake as fast as before.
  - Not taken: ticktest saw late timer ticks in 6 of 7 runs (0 of 7 without it; Cosmo hung from those), and tscpit often
    measured 3.0 to 3.4 GHz instead of 4.1 in the first milliseconds. The parts alone (only the order, only the small
    corrections, both without moving the timer) had late ticks too. Any new try has to pass ticktest and tscpit several times.
  - A host that takes the CPU away for 100 ms within a KVM_RUN: neither version helps, the TSC cannot be put back for that.

# USB emulation

- [x] USB host controllers (user, 2026-12-25): two sections [usb1] and [usb2] in the configuration, each with a
  type setting for the kind of controller, and IMGMOUNT attaching hard disks and CD-ROM drives as USB storage
  devices to a given port: -usb <controller>:<port>, or :usb:<controller>:<port> as the device. Types: uhci
  (Intel PIIX4, PCI 8086h:7112h, 2 ports) and ohci (NEC uPD9210, 1033h:0035h, up to 8 ports), PCI slots 8 and 9.
  Files: src/hardware/usb.cpp (devices, bulk-only storage, PCI, configuration), usb_uhci.cpp, usb_ohci.cpp,
  include/usb.h. The drives are those of ide.cpp, each port is an internal IDE controller as for SATA. Written with
  the UHCI 1.1 and OHCI 1.0a specifications in ~/doc/usb. Test: src/tools/usbtest. Tested on 2026-12-25:
  - usbtest on the cores normal, full, dynamic_x86, dynamic_rec and kvm, and with a save state during the reads,
    in the same and in another process.
  - Linux 6.18 (i386) on normal, dynamic_x86 and kvm: disk and CD-ROM on both controllers at once, 8 processes,
    a SCSI command that fails, about 1050 KB/s.
  - Windows 7 on kvm (disk on OHCI, CD-ROM on UHCI): its own drivers, files copied from the CD-ROM to the disk
    and compared on the host.
  - Windows XP on kvm: the same, and a save state during copying, loaded in a new process.
  - Windows ME on kvm (disk on UHCI, CD-ROM on OHCI): the same without a save state. The disk that the BIOS shows
    too (IMGMOUNT 3 ... -usb 1:1) appears once.
  - Windows 98 on kvm: installs both controllers and root hubs from its CD, finds the hard disk, and asks for a
    driver for it, as it has none for storage devices. The hard disk is D: from the BIOS, so its CD is E:.
- [x] USB tablet (user, 2026-12-25): `tablet port` in [usb1]/[usb2], a HID pointing device with absolute coordinates
  (usb_tablet.cpp). It counts as in use while it is configured and the guest asked for a report in the last 2 s; the
  other mice get no events then (`tablet disables other mice`). Results, position of the guest's cursor compared with
  the host's at 44 points:
  - Windows XP (OHCI and UHCI), 7 (UHCI), ME (UHCI): the same pixel everywhere, within 1 pixel in a scaled window.
    Clicks do not capture the mouse, a capture from before is released, Ctrl+F10 still captures.
  - Windows 7 Setup: from its first page on. Windows XP Setup has the drivers for it in TXTSETUP.SIF/HIVESYS.INF.
  - Windows ignores a report of zeros, so the coordinates start at 1.
  - Windows 98/ME with the mouse driver for the integration device (dboxmpi.drv, `mouse=` empty in SYSTEM.INI) cannot
    use the tablet: the mouse stays with that driver (mouse_notify_mode).
- [x] type=ehci (user, 2026-12-25): USB 2.0, 480 Mbit/s, src/hardware/usb_ehci.cpp, the EHCI part of the Intel ICH4
  (PCI 8086h:24CDh, up to 8 ports). There are no companion controllers for slower devices: every device of the
  emulation is a high speed one on it, the tablet too. Written with the EHCI 1.0 specification from Intel's site.
  A micro-frame has room for 13 packets of 512 bytes; without work the event comes once per ms. Tested on 2026-12-25:
  - usbtest --ehci on the cores normal, full, dynamic_x86, dynamic_rec and kvm, and with a save state during the
    reads, in the same (normal) and in another process (dynamic_x86, kvm). 5 MB/s with its transfers of 30 KB, 13 on
    kvm; type=ohci without a change.
  - Linux 6.18 (i386) on normal, dynamic_x86 and kvm: disk and CD-ROM on both controllers at once, also with two EHCI
    controllers; reads with 8 to 40 MB/s, next to 1 MB/s on UHCI and OHCI.
  - Windows 7 Setup (its command prompt) on kvm: files copied from the CD-ROM to the disk, 60 MB in 3 s, and compared
    on the host; the cursor follows the host's with the tablet. Windows Vista Setup: starts, not used further.
  - Windows XP SP3 Setup (recovery console) on kvm: the same with a file of 5 MB, and a save state while it copied
    60 MB, loaded in a new process.
- [x] type=xhci (user, 2026-12-25): USB 3.0, 5 Gbit/s, src/hardware/usb_xhci.cpp, the NEC uPD720200 (PCI 1033h:0194h,
  up to 8 sockets, each with a USB 2.0 and a USB 3.0 port). Hard disks and CD-ROM drives are SuperSpeed devices, the
  tablet a high speed one. Written with the xHCI 1.2 specification from Intel's site; version 0.96, one interrupter,
  no MSI, streams, scratchpad or saved state (a restore reports an error, so that the driver starts over). Of NEC's own
  commands only the one for the firmware version is there. Tested on 2026-12-25:
  - usbtest --xhci on the cores normal, full, dynamic_x86, dynamic_rec and kvm, and with a save state during the
    reads, in the same (normal) and in another process (dynamic_x86, kvm). The other types without a change.
  - Linux 6.18 (i386) on normal, dynamic_x86 and kvm: disk and CD-ROM on both controllers at once, next to EHCI, OHCI
    and another xHCI controller; disk reads with 70 to 250 MB/s.
  - Windows 10 (22H2, 32-bit) on kvm, 2026-12-28, with its own drivers: disk, CD-ROM and tablet. 100 MB read, written
    and compared on the disk, 100 MB compared on the CD-ROM, file system clean, switches off. Disk 8 and 6.5 MB/s, with
    `hard disk instant mode=true` in [usb1] about 140 and 115 MB/s. In the same way the disk on EHCI (about 17 MB/s) and
    the CD-ROM on OHCI (1.1 MB/s).
  - Unplugging the disk in Windows 10, the same day, with a test build: idle, while reading and while writing, on xHCI,
    EHCI and UHCI. Windows sees that it is gone, the copy ends with an error, and plugged in again it can be used;
    files copied after that were identical (xHCI, EHCI). OHCI: see below.
  - Drive menu, 2026-12-28: "Unplug USB drive" and "Plug in USB drive" for every drive on a USB port, while the image
    stays mounted. Tested with Windows 10 on xHCI (kvm, 3 times during a write), with save states, and the native menu
    of the Windows build under Wine. The menu on macOS is not tested.
  - Windows XP to 7: not tested, NEC's driver was not at hand.
- [x] OHCI, blue screen of Windows 10 (32-bit, kvm, 1 CPU) when the disk is unplugged during a write: CEh,
  USBSTOR.SYS+3915h, in 13 of 24 runs, and in 0 of 12 on UHCI. Examined on 2026-12-28, it looks like a race in Windows,
  nothing to change here:
  - The dumps: the thread of the program that writes (cmd.exe, FASTFAT, CLASSPNP, USBSTOR) is in IoStartPacket, and
    Windows unloads USBSTOR.SYS before that call returns.
  - A trace of the registers: a run with the crash and one without made the same 127 accesses in the same order after
    the unplugging. Windows had taken all endpoints out of the lists, and did not use the controller again before the
    crash.
  - OHCI makes the three attempts for a device that is gone within one frame (the specification allows it), UHCI one
    per frame. With one per frame on OHCI too, 2 of 4 runs still crashed.
  - The numbers are approximate: the test could lose a command to unplug, so in some runs nothing was interrupted.
  - Not proven: why UHCI never crashed, probably because of other timing. QEMU 8.2 is no help, it ends itself when the
    disk is unplugged during a transfer. Not tried on a real controller.
- [x] OHCI, unplugging the disk while idle and plugging it in 8 s later (Windows 10, kvm, 2026-12-29): 40 of 40 times
  it was there again, and the 30 MB read from it were the same in every round, in about 30 s.
- [x] Unplugging in Linux 6.18 (i386, 2026-12-29), on UHCI, OHCI, EHCI and xHCI, each with kvm, dynamic_x86, dynamic_rec
  and normal: 144 times, a third each while idle, reading and writing. The transfer ended with "No such device", the
  disk was gone 0.2 s later, and after plugging it in again reading, writing and comparing worked. No other
  errors in the kernel's log, and Linux switched the PC off at the end.
- [ ] USB, left:
  - USB tablet: the graphical part of Windows XP Setup is not tested (the license page comes before it).
  - xHCI: NEC's driver with Windows XP to 7, and suspend in Windows.
  - EHCI: installed Windows systems other than 10 and 64-bit Vista, and Windows 2000 SP4.
  - Windows 2000: not tested. The installation at hand (without ACPI) sees no PCI bus, and stops with 7Bh when
    `pci isa bridge=piix4` is added. A copy sees it (2026-12-29) once pci.sys, intelide.sys, pciide.sys and pciidex.sys
    of its driver.cab and Microsoft's registry entries for another IDE controller (KB 314082) are in it.
  - DOS drivers, and starting Windows Setup from a USB drive: not tested. INT 13h and MSCDEX are DOSBox-X's own.
  - Not emulated: isochronous transfers, hubs, keyboards and mice, legacy support (SMI), PC-98.

# Loading a save state writes through the guest's paging

- [x] Fixed on 2026-12-27: loading a state of Linux or Windows 98 at the DOS prompt ended DOSBox-X with a triple fault. The
  CPU component is loaded before the DOS one, which wrote to guest memory through the page tables of the guest. Paging is
  off now while "Dos" is loaded (LoadWithoutPaging in src/dos/dos.cpp; "Memory" comes later and replaces the memory), and
  DOS_Shell no longer frees its memory once the DOS kernel is gone. Tested with Linux 6.18 on the normal, dynamic_x86,
  dynamic_rec and KVM cores, loaded at the DOS prompt and in a session with Linux, and with Windows 98 on KVM.
- [x] The registers of the serial ports are in the component "Serial" (serialport.cpp), except those of a PC-98, which are in
  "PC98_RS232C". What is connected (modem, nullmodem, mouse) keeps its own state and is not in the save state.
- [x] A state of DOSBox-X's own DOS could not be loaded after another system was booted. Done on 2026-12-27, see "A state of
  DOSBox-X's own DOS loads after another system was booted" above.

# HD Audio (Intel High Definition Audio) emulation

- [x] Emulate an HD Audio controller and codec (user, 2026-12-25), because Windows 7
  has no driver for AC'97: src/hardware/hdaudio.cpp, [hdaudio] type=ich6, the
  controller of the Intel ICH6 (PCI 8086h:2668h) and a codec of our own (vendor
  D05Bh). Test: src/tools/hdatest.
  Tested on 2026-12-25 with Windows 7 (installed), KVM core: it installs its own
  driver and has Speakers, Microphone and Line In; playback (mixer capture against
  the wave file) and recording are without breaks.
- Documentation: Intel High Definition Audio Specification 1.0a, and the ICH6
  manual at https://people.freebsd.org/~chuckr/audiotech/hdarefman-ich6.pdf.
- [x] Linux 6.18 (i386, snd-hda-intel, 2026-12-29) on the cores kvm, normal, dynamic_x86 and dynamic_rec: playback and
  recording at all rates from 8 to 96 kHz, both at once, pausing, and save states during a playback. With periods of
  64 frames the driver says "IRQ timing workaround is activated": the mixer works in steps of 1 ms. Harmless.
- [x] Windows 10 22H2 (32-bit, kvm, 2026-12-29): both inputs at six rates with WASAPI in exclusive mode. Recordings at
  other rates than 48000 Hz had noise, fixed in 6f33a8eba. A gap in a recording is the guest being busy when its program
  did not read for longer than its buffer.
- Not tested: Windows Vista, Windows 7 with that fix, a real microphone (Windows builds only), and Windows XP, which
  needs an update (the UAA bus driver, KB888111).
- Not emulated: MSI, PCI power management, wake events, more than two channels,
  S/PDIF and HDMI, a beep generator, unsolicited responses (the jacks never
  change), mixing the inputs into the output.
- [x] PCI cards can share an IRQ (2026-12-25): PIC_SetIRQLine() in src/hardware/pic.cpp
  keeps which devices hold a line. Test: src/tools/irqshare (AC'97 and HD Audio);
  Windows 7 with HD Audio on the ACPI interrupt (IRQ 9). ISA cards that call
  PIC_ActivateIRQ() are not counted: a PCI card on the same IRQ can still lower
  the line for them, as on a real PC, where the two cannot share.

# Sound Blaster Live! (EMU10K1) emulation

- [x] Emulate the Creative Sound Blaster Live! (EMU10K1, PCI 1102h:0002h, with
  its joystick/game port function 1102h:7002h): the DSP (FX8010) microcode,
  the 64-voice wavetable engine, AC'97 codec, MPU-401 UART, and the SB16
  legacy emulation that Creative's DOS drivers provide in Windows DOS boxes
  and real DOS (installed from AUDIO/ENGLISH/DOSDRV, packed in DATA1.CAB).
  Done since 66e5a5c3f ([sblive]); status and open issues, including the
  game port function, are in EMU10K1-TODO.md.
- Driver to test with: the SB Live! CD at ~/emu/win98/sblive.iso (Windows 98
  drivers in AUDIO/ENGLISH/WIN9XDRV, WDM drivers in WDMDRV, DOS drivers in
  DOSDRV; the main installer is AUDIO/ENGLISH/SETUP/SETUP.EXE). Without the
  card the installer has nothing to install the driver for, and Creative's
  mixer/launcher programs may fail to start.
- Notes from installing it in ~/emu/win98 without the card (2026-12-08):
  DirectX 7.0 setup on the CD (DIRECTX/DXSETUP.EXE) spends about a minute
  in "Searching for updated DirectX Runtime Components", with the GUI
  blocked (mouse moves beep). On main-ai it took about 6 minutes: Windows
  writes the files one sector at a time and the IDE timing emulation charged
  each sector a revolution; fixed (sequential writes stream from the write
  cache), now about 45 seconds. The user saw
  a fault at "Installing Creative News" (the audio setup's InstallShield
  script, which also runs NEWS/ENGLISH/AXDIST.EXE; AXDIST.EXE alone installs
  fine). Fixed by 71471a2df: the InstallShield engine took a #GP after
  kernel32 lstrlenA(NULL) returned a length, because the normal core did not
  limit-check REPNE SCASB.

# Gravis Ultrasound SBOS

- Shared IRQ: the emulator's autoexec sets ULTRASND=base,dma,dma,irq,irq,
  the GF1 and MIDI IRQs the same. SBOS (C:\ULTRASND in ~/emu/win311, v3.82,
  resident at CC01h in the tests) then uses "call mode" ([0F1Fh] = the IRQ):
  it calls the program's Sound Blaster IRQ handler itself, with
  pushf/call far [1302h] (CC01:3AF1, CC01:4954) from inside its own GF1 IRQ
  handler (entry CC01:1843). Two problems follow, both SBOS behaviour that
  a real card with the same ULTRASND would show too:
  - [1302h] is filled only when SBOS sees, on an NMI (check at CC01:3318),
    that the IVT entry of its Sound Blaster IRQ no longer points to
    CC01:1843. It starts as 0. The doslib SNDSB test program
    (hw/sndsb/test.c, sbpirqc1.c sndsb_probe_irq_common1) probes the IRQ
    when BLASTER is not set: it hooks IRQ 3, 5, 7 one at a time and sends
    DSP command F2h. On IRQ 3 SBOS calls through the empty [1302h]:
    0000:0000, then INT 6 (#UD) over and over. Setting BLASTER avoids it.
  - When the program's handler chains to the old vector (test.c sb_irq
    does unless /nochain), it calls CC01:1843 again. That entry saves SS:SP
    in fixed words ([cs:24Ah]/[cs:24Ch]) and switches to its own stack, so
    it is not re-entrant: playback hangs at about 1.3 s.
  Since e72310919 the generated ULTRASND gives the MIDI IRQ its own line
  ([gus] "gus midi irq", 0 = auto: first of 7, 11, 12, 15, 3 not used by
  gusirq or an enabled SB/WSS/NE2000; set it to gusirq for the old shared
  line). SBOS then raises the Sound Blaster IRQ with the DMA latch Extra
  Interrupt (adf3b27c8): TEST.EXE without BLASTER plays continuously, and
  hangs in its probe with gus midi irq=5. That hang (SBOS calling 0000:0000,
  #UD returned to by the default INT 6, every 3 cycles) logged each call:
  gigabytes of log and emulated time at about 1/15 of real time, so
  -time-limit seemed not to work. Since 9a73c90a1 each vector is logged 8 times
  only: the run ends at its limit. Still open on the doslib side: hook all candidate IRQs
  before sending F2h (or take the IRQ from ULTRASND when BLASTER is
  missing), and do not chain to SBOS's own handler.
- Done: DMA latch Extra Interrupt (adf3b27c8), 2XF Register Control bits 7
  and 5 and the Status Read register (71d68a86c, SBOS answers DSP version
  2.1 on classic37/max/interwave as on a real GUS MAX; on the classic board
  it answers one byte per E1h, 5 or 1 in turn), CS4231 AUX gain (c3f1c4460,
  the GUS MAX GF1 output was 24 dB too quiet). The copyright command E3h
  is not handled by SBOS: reads return the last byte it answered (01h after
  E1h on classic37, as test.c notes for a real GUS MAX).
- Wolfenstein 3D 1.4 (~/emu/win311/WOLF3DR, copied) under SBOS with
  ULTRASND=240,3,3,5,7 and BLASTER=A240 I7 D1: it detects the Sound Blaster
  and the AdLib (its sign-on screen lights ADLIB only without a Sound
  Blaster), the digitized sounds play (pistol, knife, guards), and the
  AdLib music plays through SBOS's FM emulation, about 30 dB below the
  digitized sounds. That is the game's own mix, not an SBOS or emulation
  fault: the same new game with pistol shots (50 ms RMS, median against
  loudest) gives music -31 dB below the shots on sbtype=sb2 with OPL2 and
  -27 dB under SBOS. A direct test (one OPL voice at TL 0, then a
  full-scale 8-bit sine by DSP DMA) gives FM -14.5 dB below the DSP sine on
  the SB and -10.8 dB under SBOS; SBOS follows TL (TL 16 -15 dB, TL 32
  -27 dB, an OPL -12/-24 dB). LOADSBOS -v/-vf change only the FM level
  (default near the top: -vf32 adds about 1 dB); the digital level stays
  the same even with -v16. All SBOS output is about 20 dB below the SB
  emulation: SBOS plays its digital voice at GF1 volume EB0h-F20h (5-8 dB
  below full), center pan, and the emulator's GF1 mix leaves 6 dB headroom
  per voice (vol16bit peaks at 8192 against VOL_SHIFT 14; the FIXME in
  gus.cpp asks whether the real GF1 had that headroom, needs a real card).
  The CONFIG.WL6
  in ~/emu has all sound off (offsets 1CEh-1D3h: sound, music, digitized
  mode); the test copy set them.
- Recording under SBOS works since 1cf9d4ea0 (GF1 sampling emulated,
  [gus] "recording source"). SBOS records through the GF1 ADC: DSP 24h
  ends in 49h=A1h (start, IRQ, MSB invert) with 48h from the time
  constant, capped at B3h (about 13 kHz, the DSP 1.xx recording limit;
  48h=2Dh = 13136 Hz). Direct ADC (20h) uses 48h=0Ch and 49h=81h with a
  one byte DMA. Tested with TEST.EXE (DSP 1.xx, Record): the 1 kHz tone
  comes back at 999.8 Hz relative to 13136 Hz, silence is all 80h. DSP 4.xx
  record commands (41h, CEh) are not emulated by SBOS. TEST.EXE's
  open_wav_unique_name() in hw/sndsb/test.c leaves its loop on the first
  Record press after start-up without opening a file (the break after
  *p = '0'); a second press records.
- SBOS on gustype=max records the same way (GF1 ADC, same 13136 Hz tone
  result). SBOS 1.xx playback speed is right in emulated time: TEST.EXE
  -play of a 440 Hz WAV captured with DX-CAPTURE /A plays 29 s without a
  dropout (10 ms RMS never below 82% of the median) at 433.6 Hz, which is
  time constant D2h (21739 Hz). The slow counter seen before was the
  headless run lagging host time.
- CS4231 capture by DMA since 5775ec382 (GUS MAX and WSS). DOS test
  (own program, polls I24): 1 kHz tone in U8, S16LE stereo, u-law, A-law
  and S16BE all decode to 1000.5 Hz; WSS records silence (no recording
  source setting for [wss] yet). Windows 3.11 (scratch copy of win311,
  ULTRASND.DRV with codec_base=34C codec_int=5, ULTRASND=240,1,3,5,5):
  Sound Recorder records 22050 Hz 16-bit mono through the codec. The
  driver takes the waveIn source from C:\ULTRASND\ULTRAMIX.INI
  [Recording Source] Wave= (MIXED default, LINE, MIC; MIXER.EXE's radio
  buttons set Voice=). With Wave=LINE: steady 1000.00 Hz at 8192 peak for
  3.5 s.
- Windows 3.11 playback position through the codec (same setup): Sound
  Recorder's position moves only about twice a second. That is the driver,
  not the emulation. ULTRASND.DRV plays on dma_b (channel 3, autoinit
  5Bh) over a 16 KB buffer, sets the codec play count I15/I14 to 1FFFh
  (an IRQ per 8192-byte half) and counts those IRQs for
  waveOutGetPosition. During playback it never reads the 8237 count or a
  codec counter. The position is the bytes copied into the DMA buffer:
  16384 at the start, +8192 per IRQ (372 ms at 22050 Hz 8-bit mono), so
  it runs 8-16 KB ahead of the sound. [ultrasnd.drv] buf_size_b sets the
  half-buffer size: 4096 gives 4096-byte steps (187 ms); 4 is raised to
  512 (about 24 ms). Dropouts with small buffers not checked. Test
  program: polls waveOutGetPosition (TIME_BYTES) while playing a tone.
- Post-mix and AUX1 capture since 7b4016886: with Wave=MIXED
  Sound Recorder records CANYON.MID played through MCI to the GF1 (the
  250 ms level envelope correlates 0.96 with the emulator output, ratio
  0.98; the driver sets AUX1 to +12 dB) and a WAV played on the codec at
  the same time (440.00 Hz, steady level for 5.5 s; the driver allows full
  duplex). Idle GF1 output carries a small DC offset (-59 after the +12 dB),
  also in the emulator output. CD audio feeds the codec AUX input since
  cd19ed73b (AUX2 on a MAX, AUX1 on WSS): a 1 kHz -20 dBFS track records at
  1000.5 Hz, peak 3276, through WSS post-mix and AUX1 and GUS MAX post-mix
  (AUX2 muted: 0). The Windows IOCTL CD player has the same hook, not
  built or tested here. [wss] has a "recording source" setting since 39a718f94
  (line in tested with the tone and hiss). Not done: the mono input (not
  wired on these boards as far as known). Save states while capturing or
  sampling work since 96bb374c6 (codec state saved; GUS DMA/sampling and
  codec events re-armed after a load; loopback rings resync, not saved):
  a 10 s capture saved and loaded mid-way on WSS, the GUS MAX codec and GF1
  sampling gives a full buffer and an unbroken 1 kHz tone. GUS DRAM DMA
  across a save state (32 KB uploads in a loop, saved and loaded mid-way):
  no timeouts. It showed GUS RAM was never saved (myGUS is saved as raw
  bytes and the RAM is a pointer in it; a load also restored the saving
  session's pointer and memsize): since 15e87badc GUS RAM is a record at the
  end of the mixer component and a load keeps the pointer and size; 0 bad
  bytes read back, also when loaded in a fresh process.
  Test helpers (Win16 Sound Recorder driver, MCI player, DOS capture test)
  were in the session scratchpad.
- Other programs under SBOS (classic, ULTRASND=240,3,3,5,7, BLASTER=A240
  I7 D1, 1992 demos from ~/emu/demotest, compared with sbtype=sb2):
  - Unreal (Future Crew; menu Right, Down, Enter = SoundBlaster 16 kHz):
    on the SB, single-cycle DSP 14h blocks of 8193 bytes while the 8237
    channel is auto-init over a 1024-byte ring (the DMA wraps 8 times per
    block). Under SBOS the visuals run, the music plays about 1 s and
    stops: 58 DRAM DMA transfers into GUS RAM 30000h in about 32 ms after
    the first block, then nothing.
  - Crystal Dream (Triton; keys 4, 3 = Sound Blaster mono 16 kHz): on the
    SB, "GoldPlay" (DSP 14h of 65536 bytes, 8237 auto-init over 1 byte
    rewritten from the timer interrupt). Under SBOS no music at all.
  Settled by a trace (8237 port log with CS:IP, GF1 IRQ/voice log): both
  are SBOS's own limits, a real GUS fails the same way. SBOS's block start
  (CC01:2CAB) takes the block length from the 8237 current count (getter
  CC01:29F8), not the DSP length: Unreal's voice 18 plays 30000h-303E3h,
  the 3E3h count SBOS read, one 1024-byte ring, then the channel sits at
  3FFh. Unreal plays by polling the channel 1 count (it probes IRQs 5, 3,
  2, 10 only, never 7, and ignores BLASTER) and waits for the rest of its
  8193 bytes forever. GoldPlay's 1-byte count takes SBOS's under-4-bytes
  path. A second trap with gusirq=5: Unreal's IRQ probe hooks IRQ 5,
  catches the GF1 voice IRQ of SBOS's probe transfer and never clears it
  on the card, so the GF1 raises no further IRQ; gusirq=11 avoids that
  (SBOS's handler then gets and clears the voice IRQs) but the music still
  stops. Same with gusdma=1 matching BLASTER D1. Not
  tried: Amnesia (own protected mode, no memory managers: SBOS's NMI
  trapping cannot work), Fishtro (sound setup not worked out). Test
  harness (drun.py) was in the session scratchpad.
- The WSS CD
  audio level is right after c3f1c4460 and 7a81f2467 (AUX1 08h = unity,
  1.5 dB steps, tested with a CD image and an MSCDEX play program).
- MEGA-EM 2.07 (C:\ULTRASND\MEGAEM.EXE, needs an EMS manager) does not
  run with ems=emm386. After the VCPI switch to protected mode (0Ch) it
  does a 32-bit RETF to its selector 0009h at ring 1 with EAX=DE0Ch, into
  the VCPI server's protected mode entry: it runs the memory manager's
  code at ring 1 under its own ring 0 code (its manual's "server GDT",
  -RGDT/-FGDT). The built-in server is C++ (VCPI_PM_Handler, src/ints/ems.cpp):
  DE0Ch loads EMM386's GDT/IDT/TR itself and IRETs at CPL 1. That IRET
  used to end the emulator; since c47cac1fd it is a protected mode return
  as on a real CPU, which takes a #GP (0826h as a selector) in the built-in
  EMM386's V86_Monitor, which ends the emulator ("Unhandled opcode 0 caused
  a protection fault!", ems.cpp). On a booted MS-DOS 6.22 image (copy of
  ~/emu/demotest/msdos622hdd.16mb.vdi, HIMEM + EMM386.EXE RAM 4.49) MEGA-EM
  installs, EMUSET turns emulation on (needs the MIDI patches), and TEST.EXE
  -sc=1 -wav= -play plays through its SB emulation on GF1 voice 21 at
  21706 Hz (block copied by DRAM DMA): 433.60 Hz from TC D2h, as SBOS, no
  dropouts in 75 s, about 1 ms phase step at each single-cycle block
  switch. So the ring-1 entry works with the real EMM386 and the fault is
  in the built-in VCPI server. DX-CAPTURE /A boot -l c records across the
  boot. Built-in server: a ring 1 DE0Ch call faults like EMM386 since
  d1521e282; MEGA-EM then pattern-matches the server code (EMM386, QEMM,
  386MAX, Soft-ICE, DR EMM386: MEGAEM.EXE is LZEXE 0.91, unpacked strings
  and checks at image 0870h-0EABh, tapping at 0EABh-1770h). Since 438d190b8 the
  entry is EMM386-shaped x86 code with its table variables, and MEGA-EM
  installs and plays on ems=emm386 (433.10 Hz, no dropouts); PMODE/W,
  DOS/32A, CWSDPMI and Windows 3.11 enhanced mode still work. Limits:
  MEGA-EM needs a free page directory entry in 8-64 MB (our tables map all
  RAM: memsize >= 64 should fail with "Can not expand server Page
  Directory", confirmed with memsize=64); DE0Ch returns from the client's
  stack as EMM386. Roland emulation works (MPU-401 UART test program:
  ocarina A4/A5/E5 at 440.0/881.4/661.4 Hz, FFT resolution 1.4 Hz, snare on
  channel 10). Wolf3D under MEGA-EM: sign-on lights Sound Blaster (not
  AdLib: MEGA-EM emulates the DAC only), the demo loop's digitized sounds
  play (needs several Esc presses past the "Attention" screen).
- Documentation: ~/doc/gus (InterWave Programmer's Guide, the IW data
  sheet, UltraSound Lowlevel ToolKit 2.22). TEST.EXE drives through its
  menus with keys put into the BIOS keyboard buffer from the debugger;
  "DX-CAPTURE /A" records the output.

# Gravis Ultrasound PnP / AMD InterWave emulation

- gustype=interwave is the GF1 with a few InterWave behaviors (the
  14-voice minimum, 3X3 not reflecting the last 3X2-3X5 I/O, URCR/USRR at
  2XF used by SBOS, UMCR at 2X0 reading back), plus:
  - Done: ISA Plug and Play since feb32ca8d (card GRV0001, ident and
    resource data from a real card's serial EEPROM; doslib DUMP.EXE output
    byte-identical). The audio device's 2X0/3X0/PCODAR, IRQs and DMA
    channels apply (ports move, deactivate removes them); starts as a PnP
    BIOS leaves it, at gusbase/gusirq/gusdma. The AdLib-SB and MPU-401
    logical devices only store their registers. P3XR apart from P2XR+100h
    is supported but not tested.
  - Done: the codec since 9cc8f5796 (the CS4231 code at PCODAR, mode 3
    select, PIO playback FIFO with overrun/underrun for all CS4231 codecs).
    Variable frequency playback (CFIG3I[2], CPVFI) is done; it sets the
    record rate too. Not done: PIO record, mode 3 FIFO thresholds and
    service interrupts (CFIG3I), separate record rate (I28 in mode 3), the
    InterWave mixer
    registers (I22/I23 mic, I25/I27 output attenuation, I26 mono).
  - IWINIT 2.23 (C:\GUSPNP in ~/emu/win311, INTERWAVE=C:\GUSPNP\IW.INI):
    "UltraSound card #1 initialized." It keeps the BIOS resources (does not
    apply IW.INI's), checks 2X8/2XA (AA/55), reads 2X0 and PCODAR (FFh on
    either = "Card is busy", kernel error -19), tests the codec by PIO in
    mode 3. It leaves ULTRASND as it was.
  - Done: enhanced mode (SGMI, register 19h, written by IWINIT): 32 voices
    without the GF1 rate drop, the added synth registers (voice modes,
    offset/effects volume, LFOs, effects send, upper address bits), 16 MB
    local memory addressing, ROM space and the local memory control
    registers (LMCI 53h, LMCFI 52h, LMSBAI etc.; IWINIT writes 4Ch,
    52h-53h, 59h-5Dh). Commits 033221bc1, b20071330, 7628f0143, 2702621df,
    c9c5d698f, 65aa225e7.
  - Done: the sample ROM (GM patches) used by the InterWave drivers ("gus
    rom file", c9c5d698f; the real ROM dump works, see IWSBOS below).
  - Driver/software tests: SETUP.EXE (says the GUS IRQ fails its test),
    PLAY.EXE, Windows 3.1/95 InterWave drivers, SBOS/MEGA-EM on InterWave.
  - IWSBOS 1.43 (C:\GUSPNP\IWSBOS.BAT): works with the real GUS PnP ROM
    (~/doc/gus/interwave-rom-dump, AMDGM_1_1_ 06/08/1995, 1 MB; IWROM0.BIN
    or its first 1 MB as "gus rom file"). IWSBSLDR (scan at 5602h in the
    load image) reads the 512-byte header of each ROM bank and needs
    "INTRWAVE", series number (header byte 9) 0, and a top-level "FFFF"
    chunk whose first sub-chunk is "SBOS" (the real ROM has it at F00Bh).
    The stand-in ROM from mkiwrom.py has neither: "No IWSBOS Data Found in
    ROMs". IWSBOS plays the Sound Blaster DMA through the codec in mode 3
    with variable frequency playback (CFIG3I[2], CPVFI), emulated since
    then: the doslib dos86s test.exe plays its 441 Hz test WAV at the
    right pitch (before, 5.5 kHz from CPDFI alone, a quarter of the pitch).
    Wolfenstein 3D 1.4 under IWSBOS (BLASTER=A240 I5 D1 T3) now plays its
    digitized sounds and its AdLib music through IWSBOS's FM emulation, at
    the same pitches and similar levels as on sbtype=sbpro2. Two fixes
    were needed: 2X6 bits 5-6 now clear when the last voice interrupt is
    acknowledged through the voice control registers (IWSBOS reads SVIRI,
    which clears nothing, and looped forever on the sign-on screen), and
    389h reads as 2X9h (IWSBOS reads the captured AdLib data there; it read
    FFh, so every operator played at full attenuation). Open: in the
    a small OPL test (additive patch, modulator TL 3Fh written while
    C0h=00h, then C0h=01h) IWSBOS leaves the modulator voice at the TL it
    had before, so later carrier TL changes only partly lower the level.
    That looks like IWSBOS's own ordering, to be checked on the real card.
    Not yet checked: IWSBOS in DRAM mode.
  Documentation: ~/doc/gus (InterWave IC Am78C201-202 Programmer's Guide
  Rev 2, Am78C201A data sheet).

# ATAPI CD-ROM emulation

- [x] Bad sectors of raw CD images as read errors (6dcdcc8a7).
  The Sims (SafeDisc 1, "Sims, The (USA) (En,Es).bin", MODE1/2352) said
  "Cannot locate the CD-ROM" on every core since the ATAPI rewrite
  (4c4d3eac1); the upstream build with the old ide.cpp started it. ATAPI
  traces of both: SafeDisc sends about 150 single-sector READ CD (F8h:
  sync, header, user data, EDC/ECC) at random LBAs of its signature area
  and expects the bad sectors there to fail. The old code failed them
  (03h/11h) because CDROM_Interface_Image::ReadSectorsHost refuses a raw
  read when the intermediate field is non-zero (24801895b); the rewrite's
  read_cd_sector then fell back to building a clean sector from the user
  data with cd_encode_sector, hiding the error. The image has 802 bad
  sectors (file index = LBA 808-10093, filled with 55h, intermediate too);
  the bad-EDC set and the non-zero intermediate set are identical.
  Now CDROM_Interface::SectorHasBadEDC checks the EDC of Mode 1 and Mode 2
  Form 1 sectors (2352/2448-byte tracks only); READ(10)/READ(12) and READ
  CD with user data or EDC/ECC fail such a sector with 03h/11h, VALID set
  and the LBA in the INFORMATION field. cd_access adds the retry time
  (a revolution plus a short seek per retry, 3 retries as the read error
  recovery page reports) and stops the read-ahead there. The Sims starts
  on normal and dynamic_x86 with the error alone (checked headless); the
  user confirmed it with the delay build, which was not run headless.
  Open:
  - [x] MSCDEX: sectors that a program reads itself (INT 2Fh AX=1508h, READ
    LONG) are checked with SectorHasBadEDC since 2026-12-27, with the error
    codes of MSCDEX 2.23 (src/tools/mscdextest). In 31 raw images of games
    only The Sims has bad sectors.
  - [x] DOS files with bad sectors are read without an error (isoFile::Read).
    Stays as it is, 2026-12-29: changed images (translated games) have files
    with the wrong EDC. Do it if a protection needs it. Measured with MS-DOS
    5.0 and MSCDEX 2.23: INT 24h once, AX=1E03h (drive D; Abort, Retry and Fail
    allowed, not Ignore), DI=000Bh, also for a part of a file that is missing
    from the image. INT 21h AH=3Fh then returns without carry, AX=0, and the
    file position stays, even with good sectors in front of the bad one in the
    same request (one read of 4000 bytes from the middle of a sector returned
    the 2240 bytes in front of it).
  - [x] MODE SELECT of the read error recovery page (01h): the retry count
    and DCR are used since 2026-12-27 (src/tools/atapitest). TB and RC (the
    bad sector is transferred, then the error) are reported as not
    changeable. Windows 98 reads a CD with a bad sector correctly.
  - [x] C2 error information in READ CD stays "no errors", also for a sector
    with a wrong EDC: C2 belongs to the CIRC, for which such a sector as
    copy protections record it is correct, and images do not have it.
  - [x] Bad sectors in images without whole sectors (ISO, 2048-byte tracks)
    cannot be known. CHD and MDS have no list of them either (libchdr,
    libmirage), but a CHD with raw sectors has the wrong EDC: found since
    2026-12-27, when raw reads of CHD images did not work at all yet.
    Test for all sector formats: src/tools/atapitest/cdtrack.py.
  - [x] MDS files (Alcohol 120%, version 1): track table, audio, sessions,
    subchannel data, DVD. Tested with files written by cdtrack.py only, no
    real version 1 file was at hand.
  - [ ] MDS version 2 (DAEMON Tools) is encrypted (libmirage's image-mdx
    reads it): mounted as a plain MDF, so without audio tracks.
  - [x] Images split into several files (.mdf, .md1...), 2026-12-28. Version 1 has the names; for version 2 they are
    found by their names (FindMdfParts, cdrom_image.cpp), and the volume descriptor decides whether .mdf is the first
    or the last if there is a .md0 too. No real split image was at hand. The two real MDS files here (FMP music disc,
    ~/emu/dostest/box) are version 2 with one data track.
  - [x] Files beyond 4 GB of a DVD image had wrong data in DOS (32-bit positions on the disc in isoFile), and with UDF
    the position in the file was wrong after a read, 2026-12-28. Test: src/tools/isotest.
  - [x] READ(10) in the lead-out between two sessions failed with 3/11, READ CD with 5/21: both 5/21 since 2026-12-29, with
    the address in the INFORMATION field. MMC-1 (draft 10a) wants ILLEGAL REQUEST there, cdemu returns 5/21 too; what real
    drives return is not known (5/64 is possible as well).
  - [x] A READ that ran from a data track into an audio track returned the audio as data, without an error, 2026-12-29. Now a
    data block ends in front of the first sector that cannot be read (`readable_sectors()` in ide.cpp), and the next one
    fails: 5/64 for audio, 5/21 between sessions, 3/11 for a bad sector. Before, the good sectors of the same data block were
    lost. Tests: src/tools/atapitest/cdtrack.py; Linux 6.18 on IDE, SATA and SCSI (test program in
    ~/.cache/dosbox-x-ai-kvm-tools/cdgap); Windows 98 copies a file that ends with the last sector in front of an audio track.
  - [x] MSCDEX returned audio sectors as data too, 2026-12-29 (`ReadProgramSectors()`, INT 2Fh AX=1508h and READ LONG). Now as
    MSCDEX 2.23 with ATAPICD.SYS in MS-DOS 5.0: an error, after the good sectors in front. Test: src/tools/mscdextest. The
    CD-ROM drive on USB is the ATAPI one and was right already (Linux on UHCI, EHCI and xHCI).
  - [x] MSCDEX, raw reads of data sectors that are not in the image as whole ones (ISO files, 2048 or 2336 bytes a sector, a
    pregap that is not in the image) failed, 2026-12-29. Now made up with the ATAPI drive's `CDROM_EncodeSector()`, the same
    bytes as with Microsoft's MSCDEX on that drive. Test: src/tools/mscdextest/cdraw.py.
  - [x] Raw reads of images with 2336 bytes a sector made up the sub-header, EDC and ECC that the image has: sectors of form 2
    (2324 bytes of data, Video CD) were wrong, 2026-12-29. Now `ReadSector()` makes up only sync and header. The EDC of such
    images is not checked: `SectorHasBadEDC()` looks at whole sectors only. Tests: atapitest/cdtrack.py, mscdextest/cdraw.py.
  - [x] MSCDEX, a cooked read past the end of the disc transferred the last sectors before the error, 2026-12-29. Now nothing, as
    with Microsoft's: the drive refuses the whole command. Test: cdbad.py, no known difference in these reads is left.
  - [ ] Not tested, no drive at hand: physical CD-ROM drives. `readable_sectors()` in ide.cpp and MSCDEX leave the checks to
    the drive, since each question about a track is a command to it.
  - [x] A message in the log for images of all formats without their end, 2026-12-29 (`LogIfPartMissing()`): the size of the
    file system against the end of the data track. 8 of 124 local images are smaller than their file system, 7 of them by only
    1 or 150 sectors; in the 2 of those that were looked at no file is past the end. So only from 151 on. Files on such a disc
    still read as if they were shorter. Test: src/tools/atapitest/cdshort.py.
  - [ ] CHD files made by chdman were not at hand, the test writes its own
    (version 5, not compressed).

# Hard disk BIOS

- [x] updateDPT() (src/ints/bios_disk.cpp) writes both geometries to the drive
  parameter tables of INT 41h and INT 46h for disks with more than 16 heads in
  the BIOS geometry (images over 504 MB): the "translated" table of the
  Enhanced Disk Drive specification, signature A0h at offset 03h. Windows NT
  3.1's ATDISK.SYS programs the drive with it; a 700 MB disk (711/32/63, drive
  1422/16/63) stopped at STOP c0000221 for Floppy.SYS before.
- [x] Windows NT 3.1 wrote to an IDE hard disk at about 45 KB/s while the CPU
  was idle. Its ATDISK.SYS turns the write cache of the drive off, and the
  drive model then waited for the disk after each sector of a write command,
  a revolution (11 ms) each time. Now only the last one waits.

# SCSI host adapter emulation ([scsi])

An Adaptec AHA-1542B, an AHA-1520 (AIC-6260), an AMD Am53C974 or a BusLogic BT-948 with CD-ROM drives and hard disks
(src/hardware/scsi.cpp, issue #4837). The drives are those of ide.cpp, on IDE
controllers without registers.

- [x] Hard disk images. They need a BIOS drive number or a drive letter, and
  512-byte sectors. INT 13h goes to the image directly: the BIOS of the cards is
  not emulated. FORMAT UNIT is refused.
- [x] The AHA-1520 (SPARROW.SYS in Windows NT 3.1). It has no mailboxes: the
  driver takes the SCSI bus through its phases itself.
- [ ] AHA-1520: DMA, synchronous transfers and disconnection. The targets of both
  cards never disconnect from the bus, so with the AHA-1520 only one command
  runs at a time, as the jumpers tell the driver.
- [x] ASPI for MS-DOS, built into DOSBox-X (user, 2026-12-26): src/hardware/aspi.cpp, [scsi] `aspi=auto|true|false`, with
  every type of card. The device SCSIMGR$ is a header in the device chain, a real driver loaded later is found first. It
  goes away when a guest OS is booted.
  - Compared with Adaptec's ASPI4DOS.SYS 3.22 and ASPI2DOS.SYS 3.22: `scsitest.py --test aspi [--driver FILE]`, all CPU
    cores, save states; ASPICD.SYS 4.01a finds the CD-ROM. (ASPI4DOS.SYS needs /p334: it looks for the card at 330h.)
  - Windows 3.1, standard and enhanced mode: aspiwin.c with WINASPI.DLL 1.0 and VASPID.386 1.0, and aspitest in a DOS
    window. What these need is not in Adaptec's specification, see the comments in aspi.cpp: the fifth byte of the IOCTL,
    SRB command 7Fh, routines for protected mode, INT 2Fh AX=1605h, 1683h and 1685h.
  - Residual length (SRB flag 04h) and the extended inquiry that announces it (55h AAh at offset 4), 2026-12-31, bd2af1ee4. The
    same answers as ASPI4DOS.SYS 3.36; ASPI2DOS.SYS has it since 3.22 at least, ASPI4DOS.SYS 3.22 and BTDOSM.SYS do not.
    Windows 3.1, both modes, WINASPI.DLL (aspiwin.c) and a DOS window: the same. Not tested: a real program that uses it.
  - Fixed in 9a1499c44: no post routine was called for a DOS program in Windows 3.1 standard mode if nothing had used ASPI
    before Windows. The task switcher copies the interrupt vectors before INT 2Fh AX=1605h, so the vector is set at
    AX=4B02h/4B03h/4B05h now. DOSSHELL of MS-DOS 5.0 with the task swapper: without the fix only the first program got its
    posts, now all do, as with ASPI4DOS.SYS 3.36. Not tested: switching programs while a command is under way.
  - No scatter/gather, on purpose: ASPI2DOS.SYS 3.68, ASPI4DOS.SYS 3.36, ASPI8DOS.SYS 1.32 and ASPI8U2.SYS 1.00 all announce
    that they do not have it. The format of the list is only documented for OS/2, with physical addresses.
- [ ] ASPI, left: CDBs longer than 12 bytes, WINASPI.DLL of other makers and versions, Windows 3.0, Windows for Workgroups
  3.11 (not tested).
- [x] type=bt948: BusLogic BT-948, PCI 104B:1040 (slot 11, I/O D900h, memory F0300000h), 2026-12-29. A narrow card with
  firmware 5.07B: it has the 8 SCSI IDs of our bus, and all BusLogic drivers below know it. `iobase` gives it an ISA
  address too (off by default, as on the real card). A subclass of the AHA-1542 in scsi.cpp.
  - Tests: `scsitest.py --test bt948` and `--test disk1542 --type bt948`, all cores, save states.
  - Linux 6.18 (BusLogic.c; KVM and dynamic_x86): 48 MB written and read by three programs at once with the CD-ROM.
  - Windows 98 finds it and installs BUSLOGIC.MPD; 20 MB to and from the SCSI disk and the 71 CAB files of its CD compare
    equal (KVM and dynamic_x86).
  - Windows 2000 Setup from its four floppies, ACPI 1.0b, KVM: finds the empty SCSI disk and reads the SCSI CD, stopped at
    the license. Windows XP has no driver for the card.
  - Windows NT 3.1 Advanced Server with `iobase=330` (KVM) and 334 (dynamic_x86), 2026-12-29: BUSLOGIC.SYS finds the card,
    complete installation from the SCSI CD to the SCSI disk, starts from it, also after the cores were swapped. The 206 files
    of the text mode part, a copy of I386 (1211 files, 30 MB) and a 16 MB file compare equal; shuts down.
    With `iobase=0` its loader does not find the disk ("Could not read from the selected boot disk").
    fsck reports a cluster chain that is too long for WINNT\NETLOGON.CHG, the same one on both: a file that NT allocates in
    advance, not our matter: the same with the AHA-1542CP, and gone on one of two disks after a clean shutdown.
  - DOS: BTDOSM.SYS 4.32a, `scsitest.py --test aspi --type bt948 --driver BTDOSM.SYS`. It does not post an aborted command.
- [ ] BT-948, not emulated or not tested: target mode, SCAM, commands 03h and 83h (a SCSI command without a mailbox), the
  BIOS, Windows NT 3.5 to 4.0 (probably with `iobase=330`), a complete installation of Windows 2000. The revision, the
  size of the memory space (4 KB) and the checksum of the AutoSCSI settings are assumptions, no document was at hand.
- [x] CHOICE.COM seemed to hang in a DOS box of Windows 98 (`choice /c:y /t:y,25` in a batch file started by `run=`), not our
  bug, 2026-12-29: after a key that is not in its list it beeps and waits for the next one without the time limit (code at
  0460h), and by then the desktop has the focus, so no key arrives. With Alt+Tab to the DOS box "y" ends it. In tests,
  let AUTOTYPE press no key after the logon.
- [x] The Drive menu has entries for CD-ROM drives without a drive letter on SCSI,
  SATA and USB too, 2026-12-27 (`IDE_MenuPlaces()` in ide.cpp), with the four
  commands that such a drive can have. A new image (menu, `IMGMOUNT ... -replace`)
  and "Unmount" are a medium change for the guest now; SATA had reported another
  drive, the others nothing. Test: `src/tools/atapitest/cdswap.py`, also in
  `ahcitest` and `usbtest`; the menu was checked by hand.
- [x] Windows threw the new disc out when the disc was changed while it had the
  tray locked ("Swap disk", new image, also with a drive letter), 2026-12-28: it
  answers our EjectRequest event with START STOP UNIT (eject), which emptied the
  drive. That eject is for the old disc now (`swapped_locked_at` in ide.cpp, up to
  10 s after the change). Checked with Windows 98 on core=kvm: new image, swap with
  and without a drive letter, unmount and a new image; `cdswap.py`. Windows 2000
  did not lock the tray in this test (folder of the CD open), so it does not get
  into this case; the same steps work there. Not checked: XP.
- [x] type=aha1520pnp: ISA Plug & Play AHA-152x (ADP1522), Windows 98 finds and
  installs it. It installs the driver early in the start, when an IDE CD-ROM
  has no drive letter yet: the files of the Windows 98 CD have to be on a hard
  disk, or the file is skipped and the driver installed later.
- [x] type=am53c974: AMD PCscsi Am53C974, PCI 1022:2020 (slot 11, I/O D800h). It was
  chosen because Windows 98, 2000 and XP all have a driver for it (amsint, also in
  the text mode part of Setup), and its SCSI core works phase by phase like the
  AHA-1520; the 53C810 (1000:0001) needs an interpreter for its SCRIPTS, and the
  Adaptec AIC-78xx one for the microcode its driver loads.
  Tested on KVM: Windows 98 (installs the driver, files copied from CD to disk compare
  equal), XP SP3 Setup without any IDE (boots from the SCSI CD, installs to the SCSI disk
  and starts from it; stopped at the regional options; 5878 files copied from CD to disk
  compare equal), also with dynamic_x86 in the graphical part. Windows 2000 Setup from its
  four floppies, with ACPI 1.0b and without: finds the disk and reads the CD, stopped at the
  license. Without ACPI it needs `bios date=12/31/99` and `pci isa bridge=piix4`, or it sees
  no PCI bus and so no CD-ROM. Test: src/tools/scsitest, `--test disk974`.
- [ ] Am53C974: synchronous transfers and disconnection, the interrupt after each
  page of a page list, the EEPROM of the Tekram DC-390 (read through the PCI
  configuration space). Revision 10h is reported: for older ones the driver of
  Windows works around chip errors that are not emulated. Not tested: a DOS driver.
- [x] A Plug & Play AHA-1542 (AHA-1542CP, ADP1542): `type=aha1542cp`, 2026-12-31 (da81fdb00). Tests: `scsitest.py --test
  disk1542cp`, and `--test cdrom` and `--test aspi` with `--type aha1542cp`.
  - Windows 98 finds it and needs no restart; 20 MB to and from the SCSI disk and 12 CAB files from the SCSI CD compare
    equal. It asks for its files before the CD-ROM has a letter, as with the AHA-1520: put them on the hard disk.
  - Linux 6.18 (aha1542, KVM and dynamic_x86) moves it from 334h, DMA 6 to 330h, DMA 5; 20 MB written and read back.
  - The resource choices are from the FreeBSD 5.3 boot log of a real card (i386/77477), the board ID from FreeBSD's
    ahareg.h. Not known: the firmware revision, it is that of the 1542B.
  - Windows 95 and Windows 2000 (KVM, 2026-12-31) find it by themselves as "Adaptec AHA-154X Plug and Play SCSI Host
    Adapter". 20 MB to and from the SCSI disk and the files copied from the SCSI CD (14 and 489) compare equal. Windows 95
    needs its files on the hard disk, but no restart; Windows 2000 asks for no files, but for a restart.
  - Windows 2000 refuses access to the SCSI CD-ROM ("Access is denied") for 2 to 3 s, once after each start: it scans the
    bus again (INQUIRY to every ID, 0.5 s for each empty one, the time-out that the driver sets), reads the CD and releases
    it. No command to the drive fails. Probably its Removable Storage service, not our matter; not seen with an IDE CD.
  - Windows NT 3.1 Advanced Server, 32 MB, `iobase=330` (KVM) and 334 (dynamic_x86), 2026-12-31: AHA154X.SYS finds the card,
    complete installation from the SCSI CD to the SCSI disk, starts from it, also after the cores and the I/O addresses were
    swapped. The 206 files of the text mode part, a copy of I386 (1211 files, 30 MB) and a 16 MB file compare equal; shuts
    down.
  - Left: the floppy controller (second logical device), the BIOS, SCAM, the EEPROM commands. Not tested: Windows NT 3.5 to
    4.0 (no copy at hand).
- [x] Windows 95 works with all five cards, 2026-12-30 (KVM with `cycles=fixed 30000`, and dynamic_x86): the 19 CAB
  files of its CD and 20 MB to and from the SCSI disk compare equal. It finds the Am53C974 (whose driver it has installed
  already), the BT-948 and the Plug & Play AHA-1520 by itself, the AHA-1542B with the search for new hardware.
  - Seen once: a blue screen (0E in CONFIGMG(09)+6773) at the end of that search, with the AHA-1542B on dynamic_x86. Not
    in four more searches (two of them with this card, two without a card). The cause is not known.
- [ ] Windows 95 often hangs on KVM at "Please wait while your computer shuts down" after 60 MB were copied in a DOS box
  (2026-12-30). No SCSI problem, and not new (877df0a38: 6 of 6). Fresh copies of `~/emu/win95`, `cycles=fixed 30000`:
  - Network card removed by the search for new hardware: 7 of 7 hang. 0 of 4 with a DOS box that copies nothing, 0 of 3
    without a DOS box, 0 of 6 on dynamic_x86 with the copying. With the network card: 2 of 8.
  - Windows idles. KERNEL32 waits without a time limit for the last process, MPREXE.EXE, whose thread is in ExitThread:
    VWIN32's TERMINATE_THREAD handler, _PageFree, and there the VMM waits for the lock of a page (C00046B1). The page
    table of MPREXE has the page (7FCF1000, once 00403000), but its frame is on the free list and has no owner any more,
    so the lock that the VMM waits for is at address 0. Something released the frame before that.
  - Probably the missing TLB flush of Windows 9x (see FlushMappedCacheBlock), not proven. A flush before every KVM_RUN
    did not help (3 of 4 hang), as with Windows 98. DOSBox-X passes on the flushes that the guest does on the normal core.
  - To do: the same test with an image that is patched with patcher9x.
- [ ] OS/2 and later Windows NT versions are not tested. Windows 98 works with
  both cards. Its hardware detection, and that of Windows 95, does not find the
  AHA-1520 (it makes no access that looks for the chip), and it offers I/O 140h
  for it: set iobase=140, or change it in the Device Manager.
- The registers of the AHA-1520 follow Adaptec's AIC-6360 Data Book, as far as
  the AIC-6260 has them, and what ASPI2DOS.SYS and SPARROW.SYS expect.
- WINNT.EXE from DOS copies all files to the hard disk, so Setup does not read
  the CD-ROM afterwards. For an installation from the SCSI CD-ROM the floppy
  needs the original TXTSETUP.INF of the CD, without [MsDosInitiated].

# Floppy controller and Windows

Checked with Windows 98 (with ACPI; with the PnP BIOS only; with neither, found by
the hardware detection) and Windows XP SP3 Setup (Recovery Console without ACPI,
command prompt with ACPI), `[fdc, primary] enable=true`.

- [x] Windows 95/98/ME (HSFLOP.PDR): to find which BIOS drives belong to the
  controller, it traps the DOR port, calls INT 13h AH=03h (write!) in virtual 8086
  mode, takes the drive from the first write that turns a motor on and never lets
  the BIOS go on. Without a port write the drive was not found and the boot sector
  of the disk was overwritten. INT13_FloppyPortWriteV86() makes that port write
  (int13fakev86io, now on by default).
- [x] Windows 2000/XP (FLPYDISK.SYS): sets EOT to the last sector it transfers and
  takes a result other than R=1 for STATUS_FLOPPY_UNKNOWN_ERROR (C0000167).
- [x] An empty drive at startup had type 0 (no drive) in INT 13h AH=08h and the CMOS,
  so Windows 2000/XP had no A: at all. Now type 4 (1.44 MB).
- [x] Data rates are checked, except high density disks at 250/300 kbit/s until the
  guest has used 500 kbit/s: OS/2 1.0 reads 1.44 MB disks like that.
- Not bugs of the emulation: Windows 98 learns that the disk change line works only
  if it was active at the first access, so with a disk in the drive at startup the
  first access after the first disk change fails once. With an empty drive at
  startup (`imgmount 0 empty a.img b.img`) all changes work.
- [x] Windows 2000/XP has no 720 KB drive type and takes such a drive for a 1.2 MB one,
  where it steps two tracks at a time: only the first track of 720 KB disks can be read.
  The drive type is that of the disk in the drive at startup, so a 640 or 720 KB disk now
  counts as type 4 (1.44 MB). Windows XP takes the sectors per track of 1.44 MB disks from
  the table at ES:DI of INT 13h AH=08h: it has 18 for such a drive, with 9 XP read garbage.
  CL stays that of the disk: with 18 MS-DOS 5.0 does not format 720 KB disks, also not with
  /F:720. No setting for the type: nobody needed another one so far.
  Tested 2026-12-29: XP SP2 Setup (Recovery Console, reading) with and without ACPI, Windows
  98, FORMAT of MS-DOS 5.0, 3.21, 3.30, 4.0 and Compaq 3.31; test src/tools/floppytype.
  FORMAT.COM on decomp-001/DOS/3.3-msdos/bin-image/disk1.ima is damaged and hangs (see the
  Knowledge.md there), use another copy. That of Zenith 3.30 Plus cannot write the boot sector
  on Microsoft's 3.30: it uses INT 26h with CX=FFFFh, which that version does not have.
- [x] Windows 98, one of the two "Standard IDE/ESDI Hard Disk Controller" entries has code 10: not ACPI, but
  `int13fakev86io=false` in [ide, primary], which was the default until 2026-12-28. Windows 95 the same.
- With its own IDE driver Windows 98 copies files more slowly than through the BIOS (30 MB: dynamic_x86 45 against 35 s,
  KVM 79 against 16 s): each sector is 256 port accesses with the ISA I/O delay (0.18 ms), and KVM emulates REP OUTSW one
  word at a time (0.4-0.6 ms a sector). Measured 2026-12-28, first edition, one run each (30 MB, KVM / dynamic_x86):
  - default 77 / 39 s, `int13fakev86io=false` 17 / 22 s (35 s in an earlier run), `pci bus master=piix3` without DMA
    48 / 33 s, with DMA 35-36 / 35 s: what is left is the seek and rotation time of the emulated disk.
  - with `hard disk instant mode=true`: default 41 / 24 s, piix3 without DMA 23 s (KVM), with DMA 0.7 / 1.2 s, through the
    BIOS 1.4 s (KVM).
  - DMA was turned on in the registry: IDEDMADrive0=hex:03 in the Class\hdc key of the primary channel, and
    DMACurrentlyUsed=hex:01 in the Enum\ESDI key of the disk.
- `int13fakev86io` with other versions, tested 2026-12-28 (copied files right in all runs):
  - Windows ME: code 10 without it, works with it. Copying 32 MB: dynamic_x86 30 s with it, 9 s without; KVM 47 and 9 s.
    DMA not tested.
  - Windows for Workgroups 3.1 and Windows 3.11, with 32-bit disk access (WDCTRL) and through the BIOS: no difference.
  - 32-bit disk access of Windows 3.x needs `int13fakeio=true` in [ide, primary] and `-reservecyl 1` for IMGMOUNT, else
    Windows stops at the start: "validation failed at phase 03, 3F" (the BIOS has to report one cylinder less than the
    drive parameter table).
  - [ ] Windows for Workgroups 3.11 is not tested, nor its 32-bit file access (VFAT.386): no copy at hand.

# DEVICE.COM and network drivers

- [x] Find out why Microsoft's PROTMAN.DOS (NDIS Protocol Manager 2.1, from
  Windows for Workgroups 3.1) breaks the MCB chain when it is loaded into the
  DOSBox-X DOS kernel. It takes the first MCB from the List of Lists and assumes
  that this one covers all memory, as it does while MS-DOS processes CONFIG.SYS.
  It moves itself to the top of memory, shrinks the first MCB and adds one for
  itself (owner 0008h). In the DOSBox-X kernel the first MCB is a small one, so
  the size underflowed (E8F6h). Now DEVICE.COM makes the List of Lists point at
  the last MCB in conventional memory while the driver initializes. PROTMAN.DOS,
  NE2000.DOS and MSIPX work with DEVICE and with LH DEVICE. PROTMAN.DOS keeps
  about 100 KB of memory until NETBIND has run.

# 80-bit floating point (x87) on ARMv8 and other hosts without it

(user, 2026-12-27): Is it possible to emulate 80-bit precision on ARMv8 targets like macOS? Can it be a
dosbox.conf option, so that the user can choose between floating point precision and performance?

Yes to both. ARMv8 has no 80-bit format in hardware, and `long double` does not help: on macOS it is a 64-bit double, on
ARM64 Linux a 128-bit format that the compiler's library calculates in software. So HAS_LONG_DOUBLE is not defined there
(include/dosbox.h), nor with Visual Studio, and fpu.cpp uses doubles (FPU_HOST_DOUBLE): 53 bits of mantissa instead of
64, 11 bits of exponent instead of 15, and the precision control is ignored (the rounding control was too, see below).

- [x] Software arithmetic with integers, src/fpu/fpu_soft80.cpp: FADD, FSUB, FMUL, FDIV, FSQRT, FPREM/FPREM1, FRNDINT,
  FSCALE, FXTRACT and the compares, with precision and rounding control, denormals, exception flags and C1. The same
  bits as the x87 of a Zen 4 in 60 million random tests of each (src/tools/fpu80test).
- [x] "fpu precision" in [cpu]: auto, double, extended. Only for the builds that calculate with doubles.
  Checked on x86-64 with a build as on ARM (--disable-fpu-x86 and FPU_NO_LONG_DOUBLE), core=normal, full and
  dynamic_rec: the x87 test programs are the same as with the host's x87 but for last bits, see below.
- [x] Speed on x86-64 (Zen 4), Quake timedemo demo1, core=dynamic_rec, fixed 150000 cycles, host CPU time: old code
  11.6 s, double 11.6 s, extended 14.6 s, host x87 8.5 s. On the busy host two more runs gave 18 and 34% for extended.
- [x] The transcendental instructions (FSIN, FCOS, FSINCOS, FPTAN, FPATAN, F2XM1, FYL2X, FYL2XP1) with 128 bits inside.
  Real CPUs differ from each other in the last bit, so the results are the correctly rounded ones: 0 wrong of 4 million
  each against libquadmath, and never more than one last bit from a Zen 4. 60 to 135 ns each on a Zen 4, whose x87
  needs 80 to 100. Of the 700 sequences of LONGX 11 still differ from the host's x87, and 13 of LONGU, by such bits.
- [x] On a MacBook Pro with an M1 (macOS 26, core=normal, full and dynamic_rec): the 15 x87, MMX and 3DNow! programs of
  src/tools/cputest print exactly what the x86-64 build as on ARM prints. Host CPU time with core=dynamic_rec: Quake as
  above 12.0 to 12.5 s with double and 12.5 to 12.7 s with extended. Worst case, loops of nothing but x87 instructions:
  2.5 times for FMUL and FADD, 2.3 with an FDIV, 5 times for FSIN. So auto is extended on Apple Silicon.
- [x] double follows the rounding direction: when the program does not round to nearest, FADD, FSUB, FMUL, FDIV and FSQRT
  use the software arithmetic. The demo Explora (Hornet 1996/e/explora.zip) rounds up for its polygon edges and drew stray
  lines with double. On the M1 5233 of 5241 frames are now the same as with the x87, as with extended; before it were 446.
  To switch the rounding mode of the host for each operation instead took 2.7 s in a loop where the software needs 1.7.
- [ ] Measure it on other ARM hosts (Raspberry Pi) and in 64-bit Visual Studio builds, where auto is still double.
- [ ] If it has to be faster: a double gives the same result as the x87 if the operands are exact doubles and the
  result is exact, or if the program has set the precision control to 53 bits and the exponent stays in the range
  of a double. Then the host FPU can be used, with the software only for the rest.

Who needs it: programs that move 64-bit integers through FILD, FMUL and FISTP, compilers and mathematics programs that
use `long double`, tests for the FPU. Copying with FILD/FISTP qword is already exact. Most games do not need it.
