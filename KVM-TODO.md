# KVM CPU core: plan and status

A CPU core (`core=kvm`) that runs guest code with hardware virtualization through the Linux
KVM interface instead of emulating the CPU. DOSBox-X keeps emulating all devices (PIC, PIT,
VGA, sound, DOS and BIOS callbacks); KVM only executes instructions.

The main design constraint: DOSBox-X keeps time by counting CPU cycles, and KVM cannot count
guest instructions. The kvm core counts a cycle per nanosecond of host time the guest runs
(step 4), so `CPU_CycleMax` becomes the guest execution time per emulated millisecond:
`cycles=max` leaves room for device emulation automatically, and a fixed `cycles=` value
throttles the guest by duty cycle.

## Done

- **Callback instructions with an INT3 prefix.** `[cpu] callback int3 prefix` (auto/true/false;
  auto = on when `core=kvm`). Callbacks are written as `CC FE 38 imm16` so the kvm core sees
  them as #BP exits (`KVM_GUESTDBG_USE_SW_BP`), since #UD never reaches userspace. All emulated
  cores, the debugger disassembler and debugger breakpoints understand the prefixed form. Save
  states with the other encoding are refused. See `include/callback.h`
  (`CALLBACK_WriteInstr*`, `CALLBACK_Int3PrefixFollows`).
- **Step 1: memory map change notification.** `MEM_AddMapChangeHandler()` in `include/paging.h`.
  - `MEM_MAPCHANGE_PHYS`: what guest physical pages decode to may have changed (page
    handler, host memory behind the page, or the A20 gate alias; `pages == 0` means all).
    Reported from `MEM_RegisterHandler`, `MEM_InvalidateCachedHandler` (so memory callout
    install/uninstall and LFB moves), `MEM_SetPageHandler`, `MEM_ResetPageHandler_*`, the
    physmem map/unmap functions, A20 changes, RAM and address mask setup, memory save-state
    load, the end of `VGA_SetupHandlers` (SVGA/Tandy/PCjr bank switching changes the host
    pointer without changing the handler), and Glide enable/disable.
  - `MEM_MAPCHANGE_FIRSTMB`: `paging.firstmb[]` changed. This is a linear-to-physical remap
    of the first 1MB+64KB that DOSBox-X applies **only while paging is off**, and DOSBox-X's
    EMS emulation maps its page frame with it (`PAGING_MapPage`), not with page handlers.
    Reported from `PAGING_MapPage`, paging init and paging save-state load.
  - Rule for new code: changing the memory map must call `MEM_MapChanged()`.
    `PAGING_ClearTLB()` alone is not enough (and too frequent to use as the signal, since
    every CR3 load clears the TLB).
- **Step 2: page classification.** `MEM_ClassifyPage(page)` returns `MEM_PAGE_RAM` (reads and
  writes direct to `host`), `MEM_PAGE_READONLY` (reads direct, writes to the handler: ROM, or
  a device that maps only reads; becomes a `KVM_MEM_READONLY` slot) or `MEM_PAGE_DEVICE` (no
  slot, every access is an MMIO exit to the handler). It applies the A20 alias like
  `PAGING_LinkPage`.
- **Step 3: neutral CPU state.** `include/cpu_state.h`: `CPU_FullState`,
  `CPU_GetFullState()` and `CPU_SetFullState()`. The fields follow `kvm_regs`, `kvm_sregs`,
  `kvm_fpu` (FXSAVE layout), the debug registers and the SYSENTER MSRs. `CPU_SetFullState()`
  sets CR0 without `CPU_SET_CRX(0)`'s core and cycles auto-switching.
- **Step 4: time accounting from host time.** `include/pic.h`: `PIC_HostTimeNow()`,
  `PIC_HostTimeMark()`, `PIC_HostTimeBudget()` and `PIC_HostTimeAccount()`. Emulated time
  stays in cycles; the core counts one cycle per nanosecond of host time the guest runs
  (above 1000000 cycles per millisecond a cycle is shorter, so an emulated millisecond never
  needs more than a host millisecond of guest execution). A charge can overrun the slice by
  at most one emulated millisecond, so a long stop is not paid back.

  Tested with a stand-in core in a scratch build that spins on host time like a vCPU, with a
  simulated exit every 20 us (and every 1 ms) over 6 s of wall time:
  - `cycles=max`: emulated time 100.02% of wall time, `CPU_CycleMax` settles near 915000
    (about 91% of each millisecond for the guest; it starts at 200 when the system was idle
    and ramps up, so the guest got 72% over the whole 6 s), thread CPU only ~3 points above
    guest time even with 320000 exits.
  - `cycles=fixed 300000`: guest 29.9% of wall time, emulated time 100.00%.
  - `cycles=fixed 1000000` and above: the guest gets 97% and emulated time runs 2.6% slow (the
    loop's own overhead has no room), as with an emulated core whose fixed cycles are too
    high. Use `cycles=max` (or fixed below about 950000) with the kvm core.
  - Emulated time seen at exits never went backwards with fixed cycles, and once per run with
    `cycles=max`, presumably where auto-adjust changed `CPU_CycleMax` in the middle of a
    millisecond (`PIC_TickIndex()` divides by it; existing behaviour, not verified).
  - Worst overrun past a slice: 0.05-0.9 ms, from host scheduling and the timer granularity.

  **Convention:** every nanosecond calculation made for the KVM core gets a comment saying so
  (as in `PIC_HostTimeBudget()`), so that they are not mistaken for emulated time, which is in
  cycles and milliseconds.
- **Steps 5-7: scaffolding.**
  - `./configure --enable-kvm` (Linux on x86-64 only, needs `linux/kvm.h`) defines `C_KVM`.
    The core is `src/cpu/core_kvm.cpp` and `include/core_kvm.h` (in the Visual Studio project
    too; the file compiles to nothing without `C_KVM`).
  - `[cpu] core=kvm` is offered only in such builds. Core selection (end of
    `CPU::Change_Config`, once the CPU type and features are known) falls back, logging
    `CPU: core=kvm is not used: <reason>`, when the INT3 callback prefix is off, when
    `cputype` is below 386, or when `KVM_CoreInit()` fails (no `/dev/kvm`, no permission,
    wrong API version, a missing capability, `kvm_intel` without unrestricted guest, too few
    memory slots, or an ioctl failing). The fallback is the core the CPU type chose (normally
    the normal core). The automatic core switching only applies to `core=auto`, so it leaves
    kvm alone.
  - The CPU is set up before `CALLBACK_Init()`, so the selection calls
    `CALLBACK_ChooseInt3Prefix()` (now public, done once) to know the prefix setting.
  - `KVM_CoreInit()` checks the host (API 12; `KVM_CAP_USER_MEMORY`, `READONLY_MEM`,
    `SET_GUEST_DEBUG`, `EXT_CPUID`, `SET_TSS_ADDR`; at least 32 memory slots), creates the VM,
    sets the TSS address (needed on Intel), creates vCPU 0, maps its `kvm_run` area and sets
    the CPUID. No `KVM_CREATE_IRQCHIP`. Everything is closed at exit.
  - **CPUID** is DOSBox-X's own (`CPU_CPUID()`, leaves 0 to its maximum, including a custom
    `cpuid string`), with the leaf 1 feature bits the host KVM cannot provide removed (logged).
  - **For now the selection always falls back** ("the KVM virtual machine is ready, but the
    core cannot run guest code yet"), since there is no run loop. Step 9 replaces that with
    `cpudecoder = CPU_Core_KVM_Run`.
  - Tested on an AMD Ryzen 9 7940HS host: VM and vCPU created (32764 memory slots, immediate
    exit supported); each fallback reason; CPU types 486old (no CPUID), Pentium III, Pentium 4
    with SSE2; and the INT3/mouse/V86/DOS/4GW suite with `core=kvm` (prefixed callbacks and a
    live VM), EMM386 on and off.
- **Steps 8-13: the first milestone, the KVM core runs DOS.** `CPU_Core_KVM_Run()` in
  `src/cpu/core_kvm.cpp` is the `cpudecoder` for `core=kvm`. It boots to the DOS prompt and runs
  real mode, V86 mode (DOSBox-X's EMM386) and DOS/4GW protected mode programs (raw and VCPI).
  - **Memory slots (8):** built from `MEM_ClassifyPage()` before each `KVM_RUN` for what the
    map change notifications marked dirty; slots that did not change are kept. Read-only pages
    become `KVM_MEM_READONLY` slots. Device pages, and host memory that is not page-aligned,
    get no slot. The first MB+64KB follows `paging.firstmb[]` while paging is off (EMS).
  - **Run loop (9):** `PIC_HostTimeMark()`, `KVM_RUN` bounded by a per-thread `CLOCK_MONOTONIC`
    timer whose signal (SIGRTMIN+4) sets `immediate_exit`, `PIC_HostTimeAccount()` first on
    return. A run gets at least 2 us, so the guest always gets somewhere. Exits:
    - port I/O: the new `IO_ReadB_Checked()` and so on, without `CPU_IO_Exception()` (the CPU
      has checked IOPL and the TSS I/O bitmap already; a denied V86 port raises #GP in the
      guest, which goes to DOSBox-X's V86 monitor through the guest's IDT);
    - MMIO: `physdev_read*()`/`physdev_write*()`;
    - HLT: the state comes back and `CPU_HLT()` makes `HLT_Decode` wait for the interrupt, which
      then returns to this core;
    - #BP (`KVM_GUESTDBG_USE_SW_BP`; `debug.arch.pc` is the INT3's linear address): a callback
      (INT3 + FE 38 imm16) returns the callback number with EIP past it; otherwise a debugger
      breakpoint (`DEBUG_Breakpoint()`/`DEBUG_IntBreakpoint(3)`), otherwise the guest's own INT3,
      delivered with `CPU_SW_Interrupt_NoIOPLCheck(3)`;
    - triple fault: `On_Software_CPU_Reset()`; anything unexpected (internal error, failed entry,
      unknown exit): log the reason, CS:EIP and code bytes, and switch to the normal core.
  - **Interrupts (10):** DOSBox-X delivers them, with `CPU_HW_Interrupt()` in `PIC_runIRQs()`,
    to the state in DOSBox-X (real mode IVT, protected mode IDT and gates, V86). When an IRQ is
    pending and the guest's IF is clear, `request_interrupt_window` ends the slice as soon as it
    can take it. `KVM_INTERRUPT` is not used. NMIs use KVM_NMI.
  - **State sync (11), lazy:** the state stays in the vCPU from slice to slice. Code outside a
    CPU core that reads or changes the CPU state calls `CPU_SyncState()` (`cpu.h`) first, which
    fetches it into DOSBox-X; the core puts it back before the next `KVM_RUN`, also when an exit
    handler fetched it. Called from `CPU_Interrupt()`, `PIC_runIRQs()`, `CPU_OnReset()`,
    `On_Software_CPU_Reset()`, `CPU::Change_Config()`, `SaveState::save()`/`load()`,
    `DEBUG_EnableDebugger()` and `DEBUG_Enable_Handler()`. **Rule for new code:** anything
    outside a CPU core and outside callbacks that uses `reg_*`, `Segs`, `cpu.*` or the FPU must
    call `CPU_SyncState()` first. Callbacks already have the state.
    V86 segments are normalised on the way in (base = selector << 4, limit FFFFh, AR F3h); a
    missing TR becomes a usable busy TSS; null TR/LDT selectors come back as unusable.
  - **Debugger (12):** while the debugger is stopped, or `DEBUG_NeedsEmulatedCore()` says it
    needs every instruction (heavy debugging breakpoints and logging, interrupt breakpoints), the
    core fetches the state and runs `CPU_Core_Normal_Run()` instead. So breakpoints, BPINT, F11,
    STEPIN and the log commands work as with the emulated cores, but the guest runs emulated
    while there are breakpoints in a heavy debugging build. Without heavy debugging, physical
    breakpoints are INT3s in memory and stop the KVM core through #BP (checked before running a
    callback, as the emulated cores do). The one instruction that RUN, F5 and F10 step past a
    breakpoint (with `inhibit_int_breakpoint` set) also runs on the normal core, since KVM cannot
    run exactly one.
  - **Save states (13):** `SaveState::save()`/`load()` call `CPU_SyncState()`; the loaded state is
    put into the vCPU at the next run, and memory map changes from the load rebuild the slots.
  - **Cycles:** with `cycles=auto` the KVM core adjusts the cycles from the start as `cycles=max`
    does, and with auto-adjusting cycles it starts at 500000 (half of the host time) instead of a
    few thousand.
  - **Measured** (AMD Ryzen 9 7940HS): a `dec ecx`/`jnz` loop of 3.2 billion iterations takes
    1.9 s (dynamic core 8.5 s). Startup to the DOS
    prompt takes 0.5 s (dynamic core 0.16 s): the first slot build classifies 4 GB of pages
    (165 ms), and a callback round trip (exit, fetching and putting the state, entry) costs about
    25 us, against about 1 us on an emulated core.
  - **DOSBox-X bugs found and fixed on the way** (they affect every core):
    - `VGA_SetupDrawing()` left `vga.draw.resizing` set when it ran in `M_ERROR` mode, so a mode
      set after it never started drawing (no display, no vertical retrace events). It happened
      under KVM because the POST reached the VGA BIOS init later in emulated time.
    - The RTC: the first update after a reset rounded the time of the last update up instead of
      down (`fmod()` of a negative time), so status register A reported an update in progress
      for a whole second. Any program that read the RTC status in its first emulated second
      waited up to a second (the BIOS POST did, under KVM).
  - Tested: the INT3/mouse/V86/DOS/4GW suite with EMM386 off and on; the debugger breakpoint
    test with F5, RUN and RUNWATCH; STEPIN into a callback; VRT, SAVESTATE and LOADSTATE while
    the KVM core runs a loop.
- **Step 15: exit performance.** Measured with four small DOS programs (wall time including
  about 0.3 s of startup; dynamic core in brackets):

  | Program | What it does | Before | Now | (dynamic) |
  |---|---|---|---|---|
  | CBBENCH | 100000 INT 21h AH=30h (callback round trips) | 2.8 s | 1.4 s | (0.55 s) |
  | IOBENCH | 1000000 `IN AL,61h` (port I/O exits) | 9.8 s | 11.0 s | (1.65 s) |
  | VGABENCH | mode 13h, 20 full-screen fills | 6.6 s | 0.8 s | (0.51 s) |
  | VESABNCH | VESA mode 101h, 20 frames of 5 banks | - | 0.6 s | (0.70 s) |

  - **Registers through `kvm_run`** (`KVM_CAP_SYNC_REGS`): the general and segment registers
    (and the vCPU events) come with every exit and go back with `kvm_dirty_regs`, without
    ioctls; the segment registers only when they changed. The FPU, debug registers and MSRs
    (the "rest") stay in the vCPU until something needs them: `CPU_SyncState()` fetches
    everything, the new `CPU_SyncRegisters()` only the registers (callbacks, HLT, interrupt
    delivery). A callback round trip went from about 25 us to about 12 us.
  - **The slice timer** is armed once per slice at an absolute deadline
    (`timer_settime(TIMER_ABSTIME)`), not around every `KVM_RUN`.
  - **Coalesced MMIO** (`KVM_REGISTER_COALESCED_MMIO`) for A0000-BFFFF, and on PC-98 also for
    the fourth graphics plane at E0000-E7FFF: writes are queued in a ring in `kvm_run` instead of
    exiting, and `KVM_FlushWrites()` applies them through `physdev_write*()` as soon as
    `KVM_RUN` returns, before any exit is handled, so the order against reads and port I/O is
    kept.
  - **VGA memory is page-aligned** (`VGA_SetupMemory()`), so the pages that the SVGA bank map
    and the LFB give as host memory are mapped as RAM slots: banked VESA modes and the LFB run
    without exits.
  - **An unfinished instruction**: KVM completes an I/O or MMIO exit's instruction (with the
    data the handler left in `kvm_run`) only at the next `KVM_RUN`, and a REP string
    instruction exits again for each element. The vCPU state is not consistent before that, so
    `KVM_CompletePending()` finishes it with `immediate_exit` set before the state leaves the
    vCPU (in the sync hook). Without it, DOSBox-X delivered an interrupt into the middle of a
    `REP SCASB` on video memory.
  - **Events in flight**: when a timer signal ends `KVM_RUN` while KVM is in the middle of
    delivering a software interrupt or exception (after a page fault on the stack, typically
    right after a memory slot change), KVM keeps it and delivers it again at the next
    `KVM_RUN`, on top of whatever state DOSBox-X put. With an IRQ delivered in between, the
    return address pushed was wrong (seen: a VESA bank switch `INT 10h` ended up in the BIOS's
    boot failure stub, about one run in 20). `KVM_DropEvent()` writes the events back with
    nothing being delivered whenever DOSBox-X changed the state; the instruction, which has
    not completed, raises the event again. `KVM_GET_VCPU_EVENTS` does not even report software
    interrupts, so this has to be done blind.
- **Step 14: protected mode, V86, DOS extenders and Windows.**
  - **Windows 3.1** runs in standard mode (`win /s`) and 386 enhanced mode (`win /3`): a Win16
    test program (`GetWinFlags()`, a 1 MB huge block written and checked, the FPU, 2 seconds
    of `WM_TIMER`) gives the same results as the normal core, and Windows exits normally.
    Enhanced mode first failed with "Error loading USER.EXE": WIN386 changes its page tables
    (and reloads CR3 with the same value) inside the vCPU, so DOSBox-X's own TLB, which the DOS
    callbacks use to reach the guest's buffers, was out of date. `KVM_GetState()` now clears
    DOSBox-X's TLB whenever it fetches a state with paging on.
  - **Windows 3.0** runs the same test in standard and enhanced mode. (The 1 MB allocation fails
    in standard mode, on the normal core too.)
  - **Windows 95** (build 950) boots from a copy of the disk image and runs a Win32 test
    program started from `WIN.INI` (16 MB of memory written and checked, the FPU, `Sleep(2000)`
    against `GetTickCount()` and the performance counter, two threads with interlocked
    increments), with the same results as the dynamic core (`Sleep(2000)` measures 2003-2007 ms
    by both clocks), and shuts down. AUTOTYPE presses Enter every 10 seconds to get past the
    logon dialog. **Windows 98** is not tested yet: the image does not get to the desktop with
    the test configuration on the dynamic core either (an INT 15h AX=D800 loop, then back to
    text mode).
  - **DOS/4GW** (raw and VCPI, EMM386 off and on), and as the extender of the LFB and Voodoo
    tests below (DPMI 0800h physical mappings). Raw mode triple faulted now and then: a state
    fetched while DOS/4GW switches modes (between setting or clearing CR0.PE and the far jump
    after it) came back with real mode segments rebuilt from the protected mode descriptor
    tables, not present. `KVM_PutState()` now keeps the vCPU's own descriptor cache for the
    segment registers that DOSBox-X has not loaded since the fetch (same selector, base and
    limit, same mode; not in V86 mode, whose segments are normalised anyway). Also,
    `PIC_runIRQs()` now asks for the interrupt flag through `CPU_InterruptFlag()` first, which
    the KVM core answers from the last exit, and fetches the state only to deliver an
    interrupt: while the guest ran with interrupts disabled and an IRQ was pending, every slice
    used to be a state round trip. 48 runs without EMM386 and 18 with it all passed afterwards.
  - **Page faults raised by DOSBox-X code**: in a callback, a guest page fault goes through
    `PAGING_PageFault()`'s recursive path, which swaps `cpudecoder` for `PageFaultCore` and runs
    the guest's page fault handler on the full core with the state DOSBox-X already has; the
    KVM core is not involved. While the KVM core itself runs, `dosbox_allow_nonrecursive_page_fault`
    is set, and the only linear reads it does are those of the bytes after an INT3: the
    `FE 38` check stays within the INT3's page, and the callback number (pc+3) can only fault
    for a callback instruction that straddles a page boundary, which becomes a #PF in the
    guest at the INT3, as an emulated core's instruction fetch would.
- **Step 16: timing.** KVM's own exit costs (going into and out of the guest, a few us; KVM's
  instruction emulation for MMIO; queued writes, which are exits that KVM handles itself) are
  no longer charged as guest time: `KVM_Overhead()` estimates them per kind of exit (port I/O,
  MMIO, callback, HLT, queued write by one instruction, queued writes by a string instruction)
  from the shortest runs that ended with them, and `PIC_HostTimeAccount()` takes the estimate
  off. The log line at exit shows the estimates.
  - Since the exits during a slice are no longer charged, the slice takes longer than its
    budget, and the slice timer would fire early, an exit of its own: `KVM_TimerArm()` also
    moves the deadline later when it would fire more than a quarter early, and a slice ends at
    an exit when less of it is left than the exit cost.
  - A fixed `cycles=30000` VGA test (84000 MMIO exits, 84000 queued writes) went from 32.5 s to
    1.5 s (normal core 0.3 s). IOBENCH (port I/O exits only) got slower, 9.9 s to 11.0 s:
    `cycles=max` settles at about 21000 cycles there, so the slices are a few exits long and
    arming the timer is a noticeable part of each.
  - A Sound Blaster test (8-bit single-cycle DMA, 32000 bytes at 22050 Hz, three times, timed
    with the BIOS tick count to the IRQ) measures 26 ticks per block on the normal core and on
    KVM, at `cycles=max` and `cycles=30000`, and `DX-CAPTURE /A` records the same audio: three
    1.44 s blocks with 40 ms gaps.
  - Windows 95: `Sleep(2000)` measures 2003-2007 ms by `GetTickCount()` and the performance
    counter.
- **Step 17: machine coverage.**
  - **PC-98**: DOS runs; a test that writes text VRAM (A000) and the graphics planes (A800,
    B000, B800, E000) and dumps the readback gives byte-identical dumps on the normal core and
    KVM, with no MMIO exits (writes queued, reads direct).
  - **VESA LFB**: a DOS/4GW program sets mode 4101h, maps the LFB with DPMI 0800h, writes bytes,
    words and dwords and reads them back: identical to the normal core, no exits (the LFB is
    direct-mapped VGA memory).
  - **Voodoo**: a DOS/4GW program finds the card through the PCI BIOS, maps BAR0, reads the
    status register and writes and reads 64 KB of the LFB: identical to the normal core. Every
    access is an MMIO exit.
  - **Glide**: the Glide port handler takes guest linear addresses, so it now calls
    `CPU_SyncRegisters()` first (the paging state). Not tested: no Glide program headless.
- **Step 18: port I/O.** `KVM_CAP_COALESCED_PIO`: writes to ports with no effect the guest
  could see before its next exit are queued in the coalesced MMIO ring, in order with the
  video memory writes, and applied (`IO_Write*_Checked()`) as soon as `KVM_RUN` returns; reads
  still exit, after the queue is applied. Ports: 80h and EDh (I/O delay), the VGA DAC
  (3C6h-3C9h), the PIT command port 43h (a latch takes effect at the read that follows), the
  DMA flip-flop resets 0Ch and D8h, and the VGA index registers 3B4h, 3C4h, 3CEh and 3D4h (a
  word OUT to an index register also writes the data register, falls outside the one-port
  zone, and exits). Not the VGA data registers, which can change the memory map. A palette
  benchmark (768 single OUTs to 3C9h per frame, 200 frames, then 200000 OUTs to 80h) went
  from 4.2 s to 1.7 s (dynamic core 0.8 s); a palette test reads the palette back through
  3C7h/3C9h after every load and passes. The log line at exit lists the busiest ports.
  Ports polled most:
  - Quake (DJGPP, CWSDPMI or HDPMI32): PIT channel 0 (latch at 43h, two reads of 40h) for
    its clock, the SB16 DMA count (C6h, after a D8h flip-flop reset), 201h (joystick), the
    SB16 IRQ acknowledge (22Fh). 412000 exits in the timedemo, 237000 with the queued writes.
  - Spycraft (DOS/4GW): the MPU-401 status port 331h, the RTC (70h/71h), the PIC, the DMA count.
  - Linux (booting an install CD): PIT, the CRTC (cursor updates, 3D4h/3D5h), the PIC.
  - These are reads, or writes whose effect is immediate (PIC EOI, RTC data); they have to
    exit.
- **Step 19: callback round trips.** Profiled with CBBENCH (100000 INT 21h calls): per call
  about 5.5 us in `KVM_RUN` (VM exit and entry, KVM's FPU and vCPU switching, the same for
  every userspace exit), about 3 us in DOSBox-X (the callback itself and the main loop, as
  on an emulated core), and under 1 us of the KVM core's own work. Cut:
  - the slice timer is no longer disarmed when the core returns (two system calls per call):
    it stays armed, and if it fires outside `KVM_RUN` (its handler also sets a `fired` flag,
    since `KVM_CompletePending()` uses `immediate_exit` too) the next `KVM_RUN` returns at once;
  - the vCPU events are written back only when one can be in flight (after a `KVM_RUN` that a
    signal ended, or a full state fetch), not after every callback;
  - the vCPU events are no longer synced through `kvm_run` at every exit.
  CBBENCH stays at about 1.4-1.5 s: the exit itself is what is left. The 0.19 s that a
  start-up spends classifying all 4 GB six times is the "first slot build" open issue.
- **Step 20: more guests** (first pass).
  - **Quake 1.06** (`timedemo demo1`, 320x200): 969 frames under CWSDPMI (its own paging)
    and under HDPMI32, the same as the emulated cores, but at 45 fps against 173-194 fps on
    the dynamic core (27 fps on the normal core). 44 of 60 s are in `KVM_RUN`: every write
    to mode 13h video memory is an exit that KVM handles in the kernel (100 million queued
    writes). See the next steps.
  - **Spycraft** (DOS/4GW, SVGA, SB16, MPU-401): runs for a minute with the same video modes
    and BIOS calls as on the normal core.
  - **Linux** (an install CD, `boot -el-torito`): the kernel boots, prints to the text
    console and idles with HLT; the log is the same as on the dynamic core.
  - **OS/2 Warp 3 and 4** installers: boot from the installation diskette and stop at the
    same point as on the dynamic core (waiting with the next diskette prompt). The floppy
    controller emulation is incomplete, so OS/2 cannot be tested further yet; changing disks
    from a headless test would also need AUTOTYPE to trigger mapper handlers (`swapimg`).
  - **Windows 98** (the image stalls on the dynamic core too with the test configuration),
    **REAL/32** (installer floppies only), **Windows NT/2000**, a Glide game and **DOS/32A,
    PMODE/W**: not tested yet. RDTSC timing: Windows 95's performance counter and Quake agree
    with the emulated cores.
- **Step 21: mode 13h shadow.** While all of A0000-AFFFF is the plain chained 256-colour
  handler (`vgaph.cvga`: chain 4, no raster op, bit mask or the like, not Tseng), the KVM core
  maps a 64KB shadow there instead, in the guest's byte order, with dirty logging
  (`KVM_MEM_LOG_DIRTY_PAGES`). Each aligned dword of the shadow is one dword of VGA memory
  (`VGA_ChainedShadowable()`, `VGA_ChainedShadowLoad()`/`Store()` in vga_memory.cpp).
  - The pages the guest wrote (`KVM_GET_DIRTY_LOG`) go to VGA memory whenever the core
    returns, so drawing, callbacks, save states and the other cores always see them, and
    before the map changes at A0000 (a mode set, a bank switch, a raster op), with the bank
    and mask the shadow was loaded with.
  - `VGA_MemWriteCount` counts the writes through the VGA memory handlers (BIOS text and
    pixel output, the other cores): when it changed, the shadow is loaded again before the
    guest runs.
  - Switching to the normal core stores the shadow and drops it.
  - Quake's timedemo: 45 fps -> 203-225 fps (dynamic core 173). VGABENCH 0.66 s -> 0.34 s.
    The VGA test at `cycles=30000` 1.5 s -> 0.56 s. A test that mixes direct writes with BIOS
    pixel writes and reads (VGA13) gives a byte-identical dump to the normal core.
- **Step 22: the first slot build.** It took 162 ms: most of the handler table above RAM is
  empty at first, and looking a page up asks every device (`MEM_SlowPath()`). Pages above the
  first MB whose handler is not known yet (`MEM_PageHandlerKnown()`) are now left as MMIO and
  marked deferred; an MMIO exit on a deferred page whose handler the access made known marks
  it for the next build, so that a PCI LFB, for example, gets its slot at the first access.
  Also, a page whose handler is the last one seen without memory behind it (not readable) is
  not looked at further. The first build now takes a few ms, and every program starts about
  0.25 s sooner (CBBENCH 1.5 s -> 1.25 s); rebuilds of the whole range (A20) take about 2 ms.
- **Step 23: more guests.**
  - **DOS/32A, PMODE/W and CauseWay** (Open Watcom's DOS extenders, the LFB and Voodoo
    tests linked for each): the same results as the normal core. (Testing them found a bug in
    the emulated cores' new segment limit checks, `LSS ESP,[ESP]`, since fixed.)
  - **Windows 95** boots and runs its test on the step 21-22 build, from a fresh copy of the
    image. (A copy that had been booted and cut off several times stopped before the test
    program on every core: Windows may show a dialog about the daylight saving time change, for
    example. Use a fresh copy for each run.)
  - Not available here: Windows NT/2000 install media, a Glide program. Windows 98 and the
    OS/2 installers wait on the dynamic core too (see step 20).
- **Step 24: more guests.**
  - **Windows 98** (`~/emu/win98`, with its own `dosbox.conf`: Pentium II, 128 MB, ISA PnP
    BIOS, APM, IDE `pio32`/`int13fakev86io`; without the NE2000 and MT-32): the image has
    `BootGUI=0` in `MSDOS.SYS`, so it stops at the DOS prompt and Windows is started with
    `WIN`. That was the "stall" of steps 14, 20 and 23. With `WIN` in `AUTOEXEC.BAT` of the
    test copy, the Win32 test passes on the dynamic core and on KVM (16 MB checked, the FPU,
    `Sleep(2000)` measures 2001-2006 ms by both clocks, two threads), and Windows powers off
    (APM), which ends DOSBox-X: 51 s on the dynamic core, 81 s on KVM.
  - **Windows 2000 Professional** (`~/emu/dostest/win95/win2k.iso`, retail, no product key
    here): `WINNT` run from the DOSBox-X shell with an answer file copies the local source to
    a copy of the 1 GB DOS disk (31 s), then the disk boots through IDE: text-mode setup (the
    NT kernel, `atapi.sys`) copies the files, restarts, and GUI setup detects and installs the
    devices and stops where the answer file has no product key ("Unattended Setup is unable to
    continue because a Setup parameter ... is missing"), which is as far as it can get here.
    Text-mode setup first took more than 30 minutes: KVM's instruction emulator does `REP
    OUTSW` one word per exit (it batches `REP INSW`), 133 million exits to the IDE data port at
    8.5 us. The IDE data port and taskfile writes are queued now (see step 18; 1F0h-1F3h,
    170h-173h), and text-mode setup takes about 7 minutes.
  - **Glide**: TRIP (Kosmic, The Party 97; DOS/4GW, Glide 2.43 with its own `glide2x.ovl`)
    on the emulated Voodoo (`voodoo_card=software`), answers to its menu redirected from a
    file (AUTOTYPE does not reach it). The KVM core gave up at once: "KVM internal error,
    suberror 1" at `FSTP dword [edi+4]`. Glide writes floats to the Voodoo registers with x87
    stores, and KVM's instruction emulator cannot do x87 instructions on MMIO. Such an
    instruction now runs on the normal core (`KVM_EmulateOne()`), and the core goes on in
    KVM: TRIP renders its parts on KVM, about 27000 instructions emulated per second. Without
    `KVM_CAP_EXIT_ON_EMULATION_FAILURE` (kernel 5.17+), KVM would exit only at CPL 0 and give
    the guest a #UD at CPL 3, so the core turns it on; checked at CPL 3 with a real mode
    program in V86 mode (EMM386 active) that does x87 loads and stores on mode 12h memory:
    the same results as the normal core. TRIP shows only a black screen on the emulated
    cores unless `enable msr=true`: it reads MSRs, which KVM answers whatever DOSBox-X's
    setting is (see the findings). It does not end by itself, so its own statistics file is
    only written when it is left with Esc.
  - **OS/2**: still waits for the floppy controller emulation (no change since step 20).
  - **DOSBox-X did not quit** (SIGTERM, `-time-limit`, closing the window) while a protected
    mode program ran on the KVM core with its output redirected to a file: closing the file,
    `LocalFile::UpdateLocalDateTime()` asks the DOS date and time with `CALLBACK_RunRealInt()`,
    which DOSBox-X's own INT 21h answers only in real or V86 mode; in protected mode it went
    to DOS/4GW's handler and never came back. It now uses the host's time unless the CPU is
    in real or V86 mode (the emulated cores could hit this too, depending on where the guest
    was), and the `CALLBACK_RunReal*()` functions call `CPU_SyncState()` first.
- **Step 25: planar VGA.** Measured, and the answer is yes, 16-colour and unchained games are
  slow on KVM. FastDoom 0.9.1, `-timedemo demo1 -nosound`, AMD Ryzen 9 7940HS, `cycles=max`:

  | Renderer | normal | dynamic | KVM |
  |---|---|---|---|
  | mode 13h (`FDOOM13H`, the step 21 shadow) | 143 fps | 217 fps | 1725 fps |
  | EGA 16-colour planar (`FDOOMEGA`) | 54 fps | 187 fps | 19.4 fps |
  | mode Y, unchained 256 colours (`FDOOM`) | 103 fps | 339 fps | 4.5 fps |

  In planar and unchained modes all of A0000-AFFFF is MMIO: every read exits, and every write
  is queued but still an exit inside the kernel (about 4 us each in mode Y: 264 million of
  them in the timedemo). A planar benchmark (PLANBNCH, wall seconds including about 1.2 s of
  start-up; normal, dynamic, KVM before and after the change below): 200000 PutPixels (bit
  mask OUT, latch load, write) 1.43 / 1.48 / 8.81 / 5.27; 768000 plane reads 1.16 / 1.18 /
  3.27 / 3.25; mode X fills 1.20 / 1.23 / 1.98 / 2.11.
  - **Done:** the sequencer and graphics controller data ports (3C5h, 3CFh) are queued as
    well while no page of A0000-BFFFF is mapped directly (`KVM_QueueVGAData()`, switched at
    each slot rebuild): map mask, bit mask, set/reset, write mode and the like were an exit
    each. All video memory accesses are MMIO then, so they are applied in order with the port
    writes, also when a port write changes the memory map. PutPixel 7.6 s -> 4.0 s above
    start-up, FastDoom EGA 17.2 -> 19.4 fps. PLANTEST (map mask, set/reset, bit mask, write
    modes 0-3, XOR, latch copies, read mode 1, a memory map switch to B8000 written right
    after, chain 4 off and on in mode 13h/mode X with writes right after) dumps the same
    219600 bytes on the normal, dynamic and KVM cores.
  - **Not done here:** what is left is the exits themselves, and a shadow like mode 13h's
    cannot take reads (they load the latches) or the four planes behind one address. Step 26
    runs those stretches on an emulated core instead.
- **Step 26: planar and unchained VGA on an emulated core.** `[cpu] kvm vga core` (auto,
  dynamic, normal, off; auto is the dynamic core, or the normal core in builds without one).
  - **Switching:** the KVM core estimates how much of the guest's time in KVM goes to exits
    for A0000-BFFFF (MMIO exits and queued writes, at the measured exit costs); when that is
    40% or more over 20 ms of guest time, it fetches the full state and runs the guest on the
    emulated core, from `CPU_Core_KVM_Run()`, which stays the `cpudecoder`. Every 50 emulated
    ms it prices the period's video memory accesses through the memory handlers
    (`VGA_MemWriteCount`, the new `VGA_MemReadCount`: they do not count host memory mapped
    directly, such as the SVGA bank map or the LFB) at KVM's exit costs, and goes back to KVM
    when they would take less than 25% of the time, when the mode 13h shadow applies, or when
    the guest sets the trap flag (KVM single steps natively).
  - **Going back:** the dynamic core's code cache is reset. The guest changes code under KVM
    without DOSBox-X seeing it, and the dynamic core's code pages have page handlers of their
    own (`MEM_SetPageHandler()`), which would be MMIO under KVM; the reset puts the old ones
    back and the slots follow.
  - **TSC:** on the emulated core, `CPU_RDTSC()` goes on from the guest's TSC in KVM at the host's
    rate, but with the emulated time (`CPU_RDTSCHook`, `KVM_HeldTSC()`), and never goes back. Back in
    KVM the vCPU's TSC gets that value. Until 2026-12-29 it was the host's TSC. The emulated time
    comes in bursts there (10 ms in 1.4 ms of the host's, after the guest had fallen behind), and Linux,
    which draws its console and then measures the TSC, got 0.4 to 2 GHz instead of 4. Test:
    src/tools/cputest/tscvga.asm: 220 to 5594 MHz before, 3991 to 3993 now.
  - **Cycles:** with auto-adjusted cycles, KVM's (nanoseconds) and the emulated core's
    (instructions) are kept apart and swapped at each switch; the cycles left in the current
    millisecond are scaled and the auto-adjustment starts over. The emulated core starts at
    200000. Fixed cycles stay as they are.
  - **Measured:** FastDoom EGA 19.4 -> 217 fps (dynamic core 187), mode Y 4.5 -> 330 fps
    (dynamic 339), mode 13h unchanged (about 1650 fps, no switches). HYBTEST (8 rounds of
    planar PutPixels and CPU-only work, which switches every round) gives the normal core's
    checksum, RDTSC never goes back and runs at the same rate in both phases. Windows 3.1 with
    the 16-colour VGA driver (`win /3` and `win /s`) passes its test, switching twice;
    Windows 98 passes and boots faster (72 s; four switches at its VGA boot screens); PLANTEST,
    VGA13, LFB, Voodoo and FSTPTEST dumps are the same as the normal core's; TRIP does not
    switch (the Voodoo is not in A0000-BFFFF).
- **Debugger tools for all of the above.**
  - `MEMMAP [start [end]]` lists the physical map as `MEM_ClassifyPage` sees it (coalesced
    runs with kind, host pointer relative to `MemBase`, and handler class), plus the map
    change notifications since the last `MEMMAP`.
  - `CPUSTATE` shows `CPU_FullState` and checks that `CPU_SetFullState(CPU_GetFullState())`
    leaves DOSBox-X's own state unchanged.

  Tested in real mode, V86 (DOSBox-X EMM386), DOS/4GW 16-bit kernel and 32-bit flat code,
  with paging (VCPI) and without; all round trips OK.
- **Step 27: measurements (2026-12-18).** The benchmark set is in `src/tools/kvmbench`
  (`run.sh`: best of 3 runs at `cycles=max`, wall seconds less the start-up; AMD Ryzen 9
  7940HS, kernel 7.0):

  | Program | normal | dynamic_x86 | dynamic_rec | KVM |
  |---|---|---|---|---|
  | CBBENCH (100000 INT 21h) | 0.51 | 0.51 | 0.48 | 1.10 |
  | IOBENCH (1000000 `IN AL,61h`) | 1.58 | 1.58 | 1.56 | 9.88 |
  | OUTBENCH (1000000 `OUT 80h,AL`, queued) | 1.27 | 1.23 | 1.20 | 3.54 |
  | VGABENCH | 0.36 | 0.32 | 0.28 | 0.00 |
  | VESABNCH | 0.62 | 0.59 | 0.55 | 0.19 |
  | PLANBNCH | 0.87 | 0.85 | 0.82 | 0.21 |
  | RETRACE (70 frames polling 3DAh) | 0.99 | 0.99 | 0.97 | 1.23 |
  | PITWAIT (18 PIT reloads, polling) | 0.49 | 0.49 | 0.46 | 0.48 |

  Games (`cycles=max`, frames per second from the timedemo's own count):

  | Game | normal | dynamic_x86 | dynamic_rec | KVM |
  |---|---|---|---|---|
  | Doom 1.9 `-timedemo demo3` (mode Y) | 112 | 280 | 264 | 283 |
  | FastDoom 0.9.1 mode 13h | 206 | 342 | 333 | 1691 |
  | FastDoom EGA | 84 | 269 | 233 | 247 |
  | FastDoom mode Y | 141 | 335 | 321 | 341 |
  | Quake 1.06 `timedemo demo1` | 33.3 | 238.6 | 190.6 | 280.2 |

  - **The exit itself**: a standalone program that does nothing but `IN AL,61h` exits measures
    4.1 us per exit on this host (4.6 us with the registers synced through `kvm_run`), against
    about 1.5 us for the whole `IN` on an emulated core: cheaper exits alone cannot catch up
    with the emulated cores on port polling. DOSBox-X takes about 10 us per IOBENCH exit: the
    slice timer is re-armed (`timer_settime`) about 1.5 times per exit, and text mode's
    scanline events end about 68000 slices per second, each a trip through the main loop.
  - **Doom 1.9, FastDoom EGA and mode Y** run on the emulated core (step 26), so KVM is as
    fast as the dynamic core there.
  - **Quake** polls PIT channel 0 at its console (35 million exits in 500 s after the
    timedemo); harmless, it is waiting.
  - **Windows 98 boot** (`~/emu/win98`, 128 MB, `cycles=max`, emulated seconds from `WIN` to
    a Win32 program in `run=` that shuts down): normal 19.1 s, dynamic_x86 19.0 s, KVM 49.1 s.
    The difference was the IDE `int13fakev86io` emulation: every INT 13h sector read from
    virtual 8086 mode made about 270 round trips into the guest (one per port access, 256 of
    them for the data), 22000 sectors in this boot: 7.2 million port exits and 6.2 million
    callbacks. The fake read is now one stub in the guest (`CALLBACK_FakeIOSectorReadStub()`)
    that reads the data into the caller's buffer with `REP INSW` (one exit), and DOSBox-X
    writes the sector data over it as before: KVM 24 s, 1.6 million port exits, 0.24 million
    callbacks. With `int13fakev86io=false` KVM takes 13 s.
  - **DOSBox-X hung** in that INT 13h disk wait once (it also ignored SIGTERM): the end time
    came out as reached in `CALLBACK_IdleUntil()` (double) but not in the caller's loop (long
    double), so the loop went on forever without the machine running. Fixed; any core could
    hit it.
  - `perf kvm stat` needs root here (`perf_event_paranoid` 1, `kptr_restrict` 1); the core's
    own counters and `strace -c` were used instead.

- **Step 28: render on demand (2026-12-18).** The slice timer was re-armed and fired about
  once per slice, and in text mode there were 690000 slices a second in a port-bound guest
  (IOBENCH): 276000 of them from `VGA_DrawSingleLine` (400 lines a frame), most of the rest
  from ending a slice when less of it was left than an exit costs, as each scanline is only a
  few microseconds of guest time at cycles=max. The timer cost about 2.2 us per exit (IOBENCH
  10.4 s, 8.2 s without the timer): 425000 `timer_settime` (1.2 us each) and 345000 signals,
  most of them between slices, about 5 us each (the signal frame holds the whole AVX-512
  state). Blocking the signal outside KVM_RUN with `KVM_SET_SIGNAL_MASK` (as QEMU does) was
  slower: a vCPU signal mask costs 1.3 us on every KVM_RUN (bare exit 4.6 -> 5.9 us).
  The user's suggestion: let events that do not concern the CPU run without stopping the
  guest. For the scanline events that exists already: `scanline render on demand` draws the
  lines up to now when a register that changes the picture is written (a port write, an exit
  under KVM) or 3DAh is read, and the rest at the end of the frame, so `auto` now picks it
  for EGA/VGA with the KVM core (`KVM_CoreInUse()`). Slices in IOBENCH 690000 -> 28000; the
  other events left are four VGA events a frame, the PIT and the millisecond tick, so a
  general mechanism for deferred events has nothing more to defer for now.

  | | before | after |
  |---|---|---|
  | IOBENCH / OUTBENCH / CBBENCH | 9.88 / 3.54 / 1.10 s | 8.09 / 2.78 / 0.99 s |
  | Quake timedemo | 280 fps | 443 fps |
  | FastDoom mode 13h | 104 realtics | 79 realtics |
  | Doom, FastDoom mode Y / EGA | the same (emulated core, step 26) | |
  | Windows 98 boot | 23.7 s, 1.3 million slices | 24.8 s, 0.28 million slices |

  A text mode raster test (the background color changed in every horizontal blank, polling
  3DAh) gives identical video frames with and without render on demand on the normal core.
  On KVM at cycles=max no build shows a per-scanline gradient: a polling exit takes longer
  than a scanline, so the guest changes the color only a few times a frame, and those changes
  are drawn where they happened.
  That is fine: the KVM core is not meant for per-scanline demoscene effects, which early 1990s
  demos use and which run well on the normal and dynamic cores. It is meant for demanding
  guests such as late 1990s games and Windows 98 to XP (the user, 2026-12-18), so judge KVM
  changes by those.

- **Step 29: emulated time jitter (2026-12-18).** A guest polling 3DAh for the vertical
  retrace missed 18-30% of them at cycles=max (open issue below, now fixed). Two sources:
  short KVM_RUNs whose exit took a few microseconds longer than the estimated exit cost (only
  the excess counted, a quicker exit took nothing off, so this was a bias as well as jitter),
  and KVM_RUNs that the slice timer ended, which were charged the signal delivery (about
  5 us). `KVM_Overhead()` now charges a short KVM_RUN (port I/O, MMIO or callback exit within
  four exit costs) at most twice the running average of such KVM_RUNs plus 200 ns (the
  average follows the capped values), and a short KVM_RUN the timer ended at most up to the
  timer's deadline (`max_ran`). Long KVM_RUNs are charged as before.

  | | before | after |
  |---|---|---|
  | RET700 (700 frames polling 3DAh), cycles=max | 14.3 s | 10.5 s |
  | RET700, cycles=fixed 20000 | 36.6 s | 10.8 s |
  | RETRACE (kvmbench) | 1.61 s | 1.12 s |
  | Quake timedemo | 413-443 fps | 402-421 fps |
  | Doom / FastDoom 13h / mode Y | 264 / 79 / 516 | 276 / 79 / 523 realtics |
  | Windows 98 boot | 23.7-25.7 s | 23.7 s |
  | IOBENCH / OUTBENCH / CBBENCH | 8.09 / 2.78 / 0.99 s | 9.07 / 3.08 / 1.02 s |

  The port I/O benchmarks are slower because the jitter no longer counts: a port-bound guest
  gets less emulated time per exit, so cycles=max settles lower and the slices are shorter.
  Tried and dropped: carrying the capped part over to later KVM_RUNs (the carry is the bias,
  paying it later brings the jumps back, 11.7 s); the deadline limit for long KVM_RUNs too
  (Quake 250-400 fps, more slices); ending the slice after a timer exit when less than an
  exit cost is left (no gain); re-arming the timer when it would fire within the next exit
  (fewer early fires, but ten times the slices and RET700 11.1 s). Quake's fps varies a lot
  from run to run (250-440) with any build: the estimate of a queued VGA write's cost, which
  decides how much of its frame copy counts as guest time, comes out differently (183 or 483
  ns): worth a look.

- **Step 30: queued write cost measured (2026-12-18).** Quake's timedemo varied between
  240 and 440 fps from run to run. The two estimates of a queued write's cost (`write_cost`
  for KVM_RUNs with fewer than 64 queued writes, `burst_cost` for more) averaged the samples
  `(elapsed - exit cost) / writes` up to four times the shortest one ever seen; that shortest
  sample fell to 1 ns in every run (whenever the exit cost estimate about equalled the
  elapsed time), after which no sample counted and the estimate stayed where it was then,
  251 to 892 ns. Measured in a bare VM (`kwrite`, same host): a write instruction to a
  coalesced zone costs about 1450 ns (an exit that KVM handles itself), a REP STOSB element
  about 300 ns, and Quake's "bursts" of 64 or more writes are not string instructions (1300
  ns each). Now `KVM_MeasureQueuedWrite()` measures the cost of a write instruction once, in a
  VM of its own (real mode, 100 writes into RAM and into a coalesced zone, the difference of
  the shortest KVM_RUNs; 1406-1420 ns in every run, about 10 ms), and each queued write
  counts as that much at the most, so a string instruction's writes take the whole KVM_RUN
  and the guest's other work is what is left. Step 26 (`kvm_vga`) uses the same value.

  Quake: 400-424 fps in 23 runs; two of the first five runs after the change were slow (236,
  243 fps) with 4 times the slices, which did not happen again in the 18 runs after them,
  with the cycles governor logged or not; the host load at the time is the likely cause, not
  shown. Doom 279, FastDoom 13h / EGA / mode Y 85 / 973 / 521 realtics (before: 268 / 80 /
  987 / 525), kvmbench unchanged (OUTBENCH 3.08 -> 2.84 s), Windows 98 desktop 25.4-25.7 s
  (23.9 s with the build before; 23.7-25.7 s seen before). (Correction, 2026-12-18: every run of
  the Windows 98 test image restarts once through the keyboard controller, on every core,
  as Windows finishes its setup at the first boot, and powers off after the second boot;
  the desktop times are those of the second boot. One run here reached the time limit in
  the second boot.)

- **Step 31: page flip glitches, events before a late access (2026-12-18).** Reported by
  the user: S3 DirectDraw page flips in Windows 98 on KVM now and then showed a frame as
  if only half the new start address had been latched. KVM_Run() accounted the time of an
  exit, did the exit's port or MMIO access, and only then returned for the events that had
  come due during the guest's run (the slice timer ends a KVM_RUN at the next event, but an
  exit just after the deadline and before the timer came first). A display start latch
  (`VGA_DisplayStartLatch`) due before the guest's CRTC 0Ch write then ran after it, with
  0Dh still old. Now an I/O or MMIO exit that comes with the emulated time used up is left
  for later (`kvm.deferred_access`): the events run first, and the next KVM_Run() or
  KVM_CompletePending() (any state sync) does the access. Test: a DOS program in mode 13h
  flipping between start addresses 0000h and 1234h with CPU-only stretches in between,
  latches counted in a scratch build: torn (1200h or 0034h) 63% of the latches before, 12-
  18% after, where the two data writes are 4.6 us apart in emulated time on average (at
  `cycles=max` one host nanosecond counts as a cycle) against a 38 us flip period, so the
  rest is the latch falling between them, as it would on hardware with writes that far
  apart. kvmbench, Doom, FastDoom, Windows 98 and 95 boots unchanged.

  Quake's slow runs (step 30): the builds before and after this change, run alternately,
  were slow (210-255 fps against 400-435) in 4 and 2 of 10 runs, while the user was
  playing a video in a browser on the same machine. With the browser closed: 12 of 12 runs
  at 408-432 fps. Host load, not the KVM core (a busy thread on the same core's other SMT
  thread, likely). Benchmark only on an otherwise idle host.

- **Step 32: The Sims page flips, the latch waits for the writes (2026-12-18).** The user
  still saw page flip glitches in The Sims (`~/emu/dostest/box/sims-1-win95`, S3, DirectDraw,
  800x600; their run was with a build from before step 31). A scratch build logged every
  start address write and latch, with the game started from the StartUp folder in a copy of
  the disk (Xvfb screenshots: intro, then the neighbourhood view, which flips continuously).
  The S3 driver writes CRTC 0Dh, 0Ch, then CR69 per flip, 1.6-14 us apart in emulated time
  (at `cycles=max` a host nanosecond is a cycle, so the guest part of each exit counts several
  emulated microseconds). Torn latches in 240 s: 3 before step 31 (all the overdue latch at a
  write's own time), 2 after it (latches really between two writes of a flip). Now the latch
  event at vertical retrace (`VGA_DisplayStartLatch`, val 1 + times waited) waits 50 us while
  a start address register was written in the last 50 us, at most 5 times, with the KVM core
  only (`VGA_StartAddressWritten()` from the CRTC 0Ch/0Dh and S3 CR31/CR51/CR69 writes). The
  next frame starts drawing only at the end of vertical blank, several hundred microseconds
  later. Two runs (240 s, 300 s; about 15500 flips): 0 torn, 35 latches waited, 2 of them
  twice. kvmbench, Doom, FastDoom, Quake (418-432 fps), Windows 98 boot unchanged.

- **Step 33: The Sims' loading screen, partly written flips (2026-12-18).** The user: the
  glitches come only during the blue loading screen with the scrolling messages. Recorded
  there (DOSBox-X video capture of emulated time 115-155 s, started from the scratch build;
  frames that differ from both neighbours that agree with each other): 4-5 frames per run
  shown from a wrong start address, with step 32. There the S3 driver's three writes of a
  flip (CRTC 0Dh, 0Ch, CR69; code at 15F:B00B3F49-B00B3FFB) were up to 18 ms apart in
  emulated time: an IDE interrupt (vector 5Eh) delivered between two of them, its handler
  taking 0.3-0.4 ms of emulated time, sometimes the timer (50h) and another thread for
  milliseconds; even without one, about 9 port exits between the 0Ch and CR69 writes made
  0.3-0.5 ms (under that load of exits the cycles governor is at a low cycle rate and a host
  nanosecond of the guest counts tens of emulated nanoseconds). Dropped: holding back IRQ
  delivery 100-250 us after a start address write (`PIC_HoldIRQs`): flips spread further when
  the hold ended mid-flip, 21 odd frames. Now the latch (KVM core only) keeps which start
  address registers the last flip wrote (`vga_start_regs_flip`: CRTC 0Ch/0Dh and S3 CR69 at
  any write, CR31/CR51 only when their start address bits change, see
  `VGA_StartAddressWritten(reg)`); while only some of them were written since the last latch
  it waits (50 us at a time, up to 250 us), and then keeps the old start address for this
  frame, never two frames in a row. Two recorded runs (6314 frames): 0 odd frames, 11 latches
  kept the old address. kvmbench, Doom, FastDoom, Quake (424-428 fps) unchanged.
  A program that alternates which start registers it writes (only 0Dh on some frames, 0Ch and
  0Dh on others) would see a flip shown a frame late now and then under KVM.
- **Step 34: the Voodoo (2026-12-19).** TRIP (step 24; `voodoo_card=software`, its menu
  answered 3, 0, 0, 0, 0 from a file) drew 465 frames in a 92 s run on KVM and 10326 on the
  dynamic core. Per frame it makes about 9000 register writes and 4000 x87 stores, which KVM
  cannot emulate on MMIO (`KVM_EmulateOne()`: the full state out, one instruction on the
  normal core, the state back in).
  - **Queued writes:** the 16 MB Voodoo window is a coalesced MMIO zone that follows the PCI
    base address register (`KVM_QueueVoodoo()`, `VOODOO_PCI_GetWindow()`). Reads exit after the
    queue was applied. MMIO exits 4.2 -> 0.6 million; by itself not enough for the frame rate.
  - **On the emulated core (step 26):** Voodoo accesses and emulated instructions count like
    video memory exits, so a Glide program runs on the `kvm vga core` while it draws: 10356
    and 10716 frames, as fast as the dynamic core.
  - **Back and forth:** at first it switched 150-700 times a run in half of the runs. The
    check for going back compared the access cost with the emulated time, but the emulated
    core was at a few hundred to a few thousand cycles per ms after short stretches, so there
    were few accesses in a period and it went back, before the cycles could rise. Now: the
    accesses are compared with what the guest's work would take under KVM if that is less
    (with auto-adjusted cycles); a Voodoo write is priced as an exit; after Voodoo use it
    takes four quiet periods (200 ms) to go back, since a frame's writes come at once; and the
    emulated core starts with at least 200000 cycles. 2-3 switches in each of 10 runs of 36 s.
  - **Tried and dropped:** running up to 64 plain instructions on the normal core after an
    x87 store before going back into KVM: 547 frames.
  - Regression: kvmbench, Doom, FastDoom and Quake unchanged; Windows 98 boots and shuts down
    in 8 of 8 runs (6-10 switches at its boot screens).
  - **Glide in Windows 98:** NATURE95 (Vertigo, 1997; a Win32 Glide 2 demo with its own
    `glide2x.dll`, `fxmemmap.vxd` copied to WINDOWS\SYSTEM) draws the same scenes as on the
    dynamic core, with the software and the OpenGL Voodoo (Mesa software OpenGL). 13859
    frames in a 200 s run against 14796 on the dynamic core, 11-17 switches.
    Not tested: a full Glide game.
  - **Test runs need `[midi] mididevice=none`:** FluidSynth opens a PulseAudio connection in
    every DOSBox-X run, also with `SDL_AUDIODRIVER=dummy`. After some hundred runs the host's
    sound server (PipeWire) stopped answering, and DOSBox-X waited for it forever at start.

- **Windows XP and Vista (2026-12-24)**: measured where the time goes, with statistics per port
  in a scratch build (host: Ryzen 9 7940HS, Linux 7.0).
  - Windows' kernel writes both PIC mask registers (21h, A1h) at each change of the interrupt
    level: 35.6 million port exits in one Vista installation; the next port (the ACPI timer,
    830h) had 4.5 million. Now queued (coalesced PIO). While an IRQ is requested that only
    the masks hold back, `KVM_MaskedIRQBudget()` shortens the guest's run, so that DOSBox-X
    sees soon that the guest let it through: half the time the IRQ has waited, up to 100 us of
    emulated time, at least 20 us of guest time, no limit after 60 ms. The limit has to be in
    emulated time: at `cycles=200000` a millisecond is only 200 us of guest time, and with
    250 us of guest time as the limit an unmasked IRQ came after 0.39 ms on average, not 0.15.
    `src/tools/pictest` checks this.
  - Vista, old and new build at the same time: start to the desktop 39 and 31 s, `dir /s /b
    c:\windows` 25.0 and 9.7 s, again 17.0 and 6.6 s. Idle 3000 and 700 port exits per second
    (scratch build). Doom and Quake timed demos, Windows 95 and 98: no difference.
  - CD-ROM reads by PIO were held to about 3 MB/s by the ISA delay of 660 ns per word, with the
    host mostly idle. The data ports of a PCI bus master controller have no delay now. Vista
    Setup had the files expanded after about 5 minutes instead of 18.
  - Vista uses DMA for a CD-ROM drive only if mode page 2Ah says that it reads DVDs or writes;
    the drive reports DVD-ROM reading now.
  - An exit to user space costs 4.1 us on this host with a minimal KVM program, one that KVM
    handles itself 0.8 us. The kernel's VMSCAPE mitigation (an IBPB before the return to user
    space) is probably a large part of it; not measured (needs `vmscape=off` at boot).
  - No gain: queuing 1F4h-1F6h and 174h-176h too.

## Findings to keep in mind

- **Segment access rights** are kept in `Segs.ar[]` now (VMX format, `include/regs.h`): a
  protected mode load takes them from the descriptor (accessed bit set), a virtual 8086 mode
  load sets F3h, a real mode load leaves them, a null selector is `SEG_AR_UNUSABLE`, and
  SYSENTER/SYSEXIT set their fixed ones. `CPU_GetFullState()` uses them in protected mode instead
  of reading the descriptor tables, so a descriptor changed after the load, or the real mode
  segments still loaded right after setting CR0.PE, come out as the CPU has them. (Real and
  virtual 8086 mode keep the fixed access rights VM entry needs.) The emulated cores do not use
  them for access checks. The KVM core still keeps the vCPU's own cache for segments DOSBox-X
  did not load (step 14), which is no longer needed for this.
- **V86 segments must be normalised for KVM.** VM entry requires base = selector << 4, limit
  = FFFFh and access rights F3h for every segment in virtual 8086 mode. DOSBox-X now sets all
  of that at every virtual 8086 mode segment load (`CPU_SetSegV86Hidden()`), including CS
  (IRET, task switch, far JMP/CALL/RET) and the reloads when DOSBox-X's EMM386 enters virtual
  8086 mode again for Windows (`WinVM86Ctl()`, which loaded CS/DS/ES/SS before setting VM and
  left FS/GS alone); with `segment limits=false` the limit is ~0 like everywhere else. The KVM
  core still normalises on the way in, which covers `segment limits=false`.
- **`segment limits=false`** stores `~0` limits (unreal everywhere). KVM always enforces
  limits, so under KVM that option has no effect. It is on by default.
- **EMM386 V86 runs with paging now**, as EMM386.EXE does (`CR0=80000011`): DOSBox-X's
  EMM386 builds page tables that map all of RAM to itself (the CPU reaches its GDT, IDT and TSS
  above 1MB through them, and DOSBox-X copies extended memory by linear address) and maps the
  EMS pages into the first MB (`EMM_SetPTE()`), at a cost of a page directory and one page
  table per 4MB of RAM. VCPI DE01 hands clients those entries, and DE0C from protected mode
  reads the V86 frame through the client's paging before switching to EMM386's. The
  `firstmb` remap stays for EMS without virtual 8086 mode (`ems=true`) and is not applied
  while paging is on. When DOSBox-X changes the guest's page tables itself,
  `PAGING_GuestPageTablesChanged()` tells the KVM core, which flushes the vCPU's TLB (setting
  the special registers with another CR3 and back).
- **Host pointers must be page-aligned for KVM slots.** `MemBase` is page-aligned when it
  comes from mmap (normal Linux build, memory file). It is not page-aligned from `malloc`
  (GameLink) or from `new[]` (the non-mmap fallback). VGA memory (`vga.mem.linear`) is
  allocated page-aligned since step 15.
- **Mode 13h and planar VGA go through device handlers** (`VGA_ChainedVGA_Handler`,
  `VGA_UnchainedVGA_Handler`), so every access is MMIO; writes are queued (coalesced MMIO),
  reads exit. Only the SVGA bank map (`VGA_Map_Handler`), LFB, Tandy/PCjr and Hercules
  handlers map host memory directly.
- **A queued write still costs an exit inside the kernel**: a single write instruction is a
  full exit that KVM handles itself (about 3-4 us on the test machine); the writes of a
  string instruction (`REP STOSB`) are queued by KVM's instruction emulator in one go (well
  under 1 us each). Only the userspace round trip is saved.
- **KVM delivers software interrupts again after an interrupted delivery**, and
  `KVM_GET_VCPU_EVENTS` does not report them (the API has no field for the instruction
  length). Any change of the state by DOSBox-X has to write the events back (see
  `KVM_DropEvent()`).
- **DOSBox-X's TLB** is filled from guest page tables that the guest changes inside the vCPU
  without DOSBox-X seeing it (INVLPG, CR3 reloads with the same value), so it is cleared at
  every state fetch with paging on. Code that reads guest linear memory outside callbacks
  (device handlers, events) also needs `CPU_SyncRegisters()` for the current CR3.
- **RDTSC** reads the host's TSC (with KVM's offset), not a count derived from emulated
  cycles. Its rate is the host CPU's.
  It also goes on during the exits, which are not the guest's time. With cycles=max a guest that began to poll a port
  got only a fifth of the emulated time that passed for the host until the cycles were adjusted (up to 250 ms), so a TSC
  measured with the PIT in 5 ms came out at 18 GHz instead of 4 (Linux). Since 2026-12-26 `KVM_KeepUp()` charges at least
  the host's time of each KVM_RUN with its exit (the delay of I/O ports included), only with auto-adjusted cycles. Test:
  src/tools/cputest/tscpit.asm (18700 MHz before, 4050 after, 3985 over 0.9 s). Linux then reads 3.4 to 4.1 GHz. Quake
  415 -> 455 fps, Doom and kvmbench the same, polling 3DAh for the retrace steadier.
- [x] The Windows 98 test image (~/.cache/dosbox-x-ai-kvm-tools/w98) did not get to the end of the run in some starts
  (2026-12-26). Not a DOSBox-X fault, two causes:
  - The test ran without `serial1=disabled` and `serial2=disabled`, which the image was installed with: Windows found
    new ports and waited for its CD ("serial.vxd"). Use the run.conf next to the image.
  - The missing TLB flush of Windows 9x again (FlushMappedCacheBlock, see TODO.md; image not patched with patcher9x):
    DirectCD crashed 3 times while its CDRTC.DLL was loaded. With the serial ports disabled 1 of 35 starts failed, on a
    busy host. A trace of a failed start had all 33268 sectors right, with the right page in the disk cache. The copy
    that Windows made of it had another page of the cache, with the address corrections of the right one applied to it.
- **`MEM_SlowPath` conflicts**: when two devices claim a page, the handler table entry is left
  empty and resolved on every access. `MEM_ClassifyPage` returns whichever handler won.
- **Guest physical 0xfffbc000-0xfffbffff is KVM's** (identity map page and the TSS set with
  `KVM_SET_TSS_ADDR`, see `kvm_tss_addr` in `core_kvm.cpp`). No memory slot may cover it.
- **CPU types without CPUID** (386, 486old): under KVM the CPUID instruction still runs (it
  returns zeros) and the EFLAGS ID bit can still be toggled, so CPUID detection finds a CPUID.
  Likewise `fpu=false` cannot remove the FPU. These are limits of running on real hardware.
- **MSRs**: KVM answers RDMSR and WRMSR itself, so `enable msr=false` does not take them away
  under KVM (TRIP needs `enable msr=true` on the emulated cores and runs on KVM without it).
- **KVM's instruction emulator** (used for MMIO) cannot do x87 instructions (Glide's FSTP to
  the Voodoo registers): the KVM core runs such an instruction on the normal core (step 24).
  It does `REP OUTSW`/`OUTSD` one element per exit (it batches `REP INSW`), which is why the
  IDE data port writes are queued.
  For other ports `KVM_RepOut()` does most of a long `REP OUTS` itself since 2026-12-29: after four exits
  of the same instruction it takes the registers, sends the elements up to the end of the page while there
  is emulated time, and leaves the last one to KVM. Before, each element cost about 10 us, since KVM enters
  the guest again after each. In 1000 bytes per second, before / after / dynamic_x86: NE2000 packets 190 /
  2850 / 3690, writes to an AHA-1520 (`REP OUTSW` of 128 bytes) 216 / 1336 / 2912. Not in long mode.
  Test: src/tools/cputest/repouts.asm.
- **Windows 98 image** (`~/emu/win98`): `BootGUI=0`, it boots to the DOS prompt. A test copy
  needs `WIN` in `AUTOEXEC.BAT` (step 24).
- **Changing the CPU type at run time** calls `KVM_CoreInit()` again, which sets the CPUID
  again. Newer kernels refuse `KVM_SET_CPUID2` with different values after the vCPU has run,
  so once the core runs, a CPU type change needs a new vCPU (keeping the state through
  `CPU_FullState`).
- **Prefetch CPU types** (`*_prefetch`) stop DOSBox-X with an error unless the core is normal
  or auto, which includes kvm.
- **Pages above 4GB** (`memory file` + `Mem4GBPageHandler`) are plain RAM in the memory file
  and have a slot of their own since 2026-12-26 (`KVM_ApplyMapChanges()`), for PSE-36 and PAE guests.
- **Intel hosts** (tested 2026-12-27) differ from AMD hosts in this:
  - VMX keeps CR0.NE set for the CPU whatever the guest has there. An x87 exception that is not masked gives the guest
    #MF (INT 10h) and not a stop until IRQ 13. `kvm_dnow` has breakpoints on the guest's #MF handlers for that. Windows
    98 has two interrupt tables, one with a ring 0 gate for vector 10h and one with a ring 3 gate. An exception in ring
    0 through the second becomes #GP, so the #GP handler is watched too, as long as x87 exceptions are not masked. Do
    not decide that from the table that is loaded at the moment: the guest changes it without an exit.
  - VM entry is refused (reason 80000021h) with "blocking by STI" and IF clear. `KVM_PutState()` clears it when DOSBox-X
    has changed the registers.
  - There is no SYSCALL in 32-bit code, KVM's emulation of it is wrong in long mode (see TODO.md).
- **The ring of queued writes** has room for 169, but Linux 6.1 can take it as full with 85, depending on the
  position in it. The write then exits, which works; only the measurement of the cost failed.

## Open issues of the KVM core

- **Callback round trips** cost about 10 us (an emulated core: about 2.5 us including the
  callback), most of it KVM's exit and entry. `CALLBACK_Idle()` is a round trip per call in
  DOSBox-X's own wait loops.
- **Port I/O exits** cost 5-7 us each in the kernel, so a guest that polls a port (a PIT or
  status port in a tight loop) runs at a fraction of the emulated cores' speed (IOBENCH).
  Port reads always exit; writes that can be queued are (step 18).
  Skipping ahead to the next change of the value when a guest polls a port was considered and
  dropped (2026-12-19). At cycles=max emulated time follows host time, so a loop that waits
  for the retrace or a timer ends when it should however few reads it makes (700 frames of
  polling 3DAh take 10.5 s, 10.8 s at cycles=fixed 20000, step 29): skipping would only save
  host CPU time. What exits do slow down is loops that count reads (timeouts, detection) and
  reads that wait for nothing, where skipping does not help, and advancing the time at each
  read would make a counted loop slower still. Port exits, one run each, from the log line at exit:

  | Guest | Port I/O exits | Mostly |
  |---|---|---|
  | FastDoom mode 13h timedemo | 1674 | palette |
  | Doom timedemo | 23288 | 70h/71h writes |
  | Quake, 60 s | 4.7 million | 40h reads, waiting at the console after the timedemo |
  | Windows 98, boot and shutdown, 39 s | 1.03 million | 40h 303000, 3DAh 242000, A1h writes 97000, 22Eh 66000, 1F7h 54000, 331h 49000 |

  In Windows 98, 22Eh and 331h look like counted loops of 65536 and 3 x 16384 reads (sound card
  detection), under a second together. The ports other than 40h and 3DAh come to
  about 490000 exits, 3-4 s at 6-9 us each, spread over many devices.
- **Exit-heavy guests at low fixed cycle counts (2026-12-30, cbac2edd5).** Exits that took longer than the estimate were
  charged to the guest, quicker ones took nothing off: 0.1-0.2 us per exit, of the 3 or 20 us that an emulated
  millisecond has at 3000 or 20000 cycles. With fixed cycles quicker exits now pay for slower ones (`kvm.exit_credit`),
  and a KVM_RUN with queued writes that the slice timer ended is not charged half an exit. Emulated ms, one run each:

  | | normal | KVM before | KVM since |
  |---|---|---|---|
  | OUTBENCH, 20000 cycles | 924 | 13534 | 2120 |
  | IOBENCH, 20000 cycles | 1150 | 23363 | 10261 |
  | CBBENCH, 3000 cycles | 251 | 13640 | 5278 |
  | 200000 loops of 100 turns and one port read, 3000 cycles | 27401 | 28340 | 9424 |

  Windows 95 did not like it: about half of its starts at `fixed 30000` stopped with "Windows protection error" (0 of 43
  with the builds before). `max_ran` was applied before the cost of the exit was taken off, so a guest with little left of
  its time slice was charged nothing for what it ran. Fixed the same day by the old order (18f790c19): 0 of 27 starts, 8 of 13
  with the build before in the same run. The faster exits stay, only port reads lost a little (12.6 s instead of 10.2).
  When comparing builds: it depends on the load of the host (none of 10 starts failed while a compiler ran), so run them
  alternately, on an idle host.

  At 100000 cycles no difference. Not at `cycles=max`: OUTBENCH was 28% slower with it. Windows 98 at 30000 cycles is at
  the desktop after 19 instead of 23 s. 2 of about 140 starts stopped before the desktop, 0 of 137 with the build before;
  0 of 80 each in the last series. The screens of those two were not seen. Later stops at 30000 cycles showed the known
  crash of Explorer (Windows 9x TLB fault, the image is not patched): 2 of 128 starts, 5 of 143 with `KVM_RunFirst()`.
- **Planar and unchained VGA modes** (16 colours, mode X/Y) exit for every video memory
  access under KVM; the guest runs on an emulated core while that dominates (step 26). It goes
  back after four periods of 50 ms in a row with little access (2026-12-28; one period before, four
  only after Voodoo use). Measured in 45 s: Duke Nukem 1 3 switches instead of 88 and 16 frames
  per second as on the dynamic core instead of 14.7, Cosmo 10 instead of 182 and Keen 4 11 as
  before, both with the same frame rate; Wolfenstein 3D, FastDoom and Quake unchanged.
  Resetting the dynamic core's code cache at each switch back costs 0.02-0.05 ms and
  translating the code again 1.0-1.6 ms: at most 0.5% of the time (Cosmo, 170 switches).
- **Timer interrupts back to back (2026-12-28).** Cosmo sometimes hung at its start (2 of about
  165 runs): it sets its tick counter to -1 and waits for 0, and two ticks came before its loop
  ran again. A KVM_RUN was charged up to 20 us more than its budget (a whole emulated millisecond
  at 20000 cycles), and an exit for an interrupt window its whole cost. Now: the budget at the
  most, the cost of an interrupt window exit is estimated like that of the others, and a KVM_RUN
  that ended more than 20 us late (the host ran something else) is charged a quarter of its
  budget. Test and numbers: `src/tools/pictest/ticktest.asm`. Taking the thread's CPU time for the
  time the guest ran did not help. CBBENCH takes about 5% longer.
- [x] **Cosmo still hung at its start at times** (fixed 2026-12-30, 776e4cff5), the item above did not end it: 10 of 138 starts
  before the change for exit-heavy guests, 7 of 258 with it, at 8000 and 20000 fixed cycles. The log at the exit then had
  only `out 020h` (about 7900 in 8 s): the timer interrupt went on, the program waited. The cause was the same: the next
  tick waited already when the handler returned. Now the guest runs up to 64 instructions on the normal core before an IRQ
  is delivered, below 200000 cycles (`KVM_RunFirst()`): 0 of 120 starts, and `ticktest` sees no late tick at all.
  - Only once for each IRQ: Windows 98 waits for the timer in a loop that enables interrupts for an instant, and the 64
    instructions always ended with interrupts disabled. The IRQ never came, and it hung at its logo every time.
  - The rest of the time slice has to go to `CPU_CycleLeft` meanwhile. Without that the emulated time jumped ahead and
    back: PITWAIT saw reloads that were none, and Windows 98 stopped with the NDIS protection error (the delay loop,
    see below) in 6 of about 208 starts at 150000 cycles, 0 of 256 since.
  - Not tested: a busy host, an Intel host.
- **Short slices** (exit-bound guests at `cycles=max`): re-arming the slice timer takes about 5% of the time of a port
  read (measured 2026-12-30). Not worth a change.
- [x] **Paging changes inside the guest were not noticed** until the state was fetched (fixed 2026-12-28): the EMS page
  frame (`firstmb`) followed the paging state that DOSBox-X saw last. A program that turned paging on, called the
  BIOS and went back to real mode read the RAM below the EMS pages, and its writes went there. Now CR0 in
  `kvm_run` is checked before each KVM_RUN, and while paging is on nothing is mapped at the page frame: the first access
  after paging was turned off exits, and goes to the EMS page. Left: right after paging was turned on, the EMS pages
  are still there until the next exit, and hosts without `KVM_CAP_SYNC_REGS` are as before. Test: `src/tools/emspaging`.
- **A port handler that reads guest linear memory and faults** (`GuestPageFaultException`)
  while its I/O exit is still pending would raise the #PF after the I/O instruction instead
  of at it. No such handler is known to fault in practice (Glide's parameters are in DOS
  memory).
- **A KVM internal error at Windows 95 shutdown**, seen once in four runs: "suberror 3"
  (an exit while delivering an event) with a nested page fault at C000ABF0, in real mode at
  0661:0602 just before Windows reloads the IDT. The IDTR still had Windows' protected mode
  base, so delivering any event read the "IVT" from unmapped memory, which KVM cannot
  emulate during delivery. The core switches to the normal core when it happens (the shutdown
  then finishes). The event being delivered is not known yet; the log line now includes
  the vCPU events and the IDT.
- **Windows 95 stops with "Windows protection error. You need to restart your computer."**
  at start-up in about one run of four on KVM (`~/emu/win95`, 32 MB, a fresh copy each run;
  then real mode at 0661:072C, the loader's halt loop after printing the message); 12 runs
  on the normal core never did. **Windows 95's own fast-CPU bug, not the KVM core
  (2026-12-18):** two drivers calibrate a delay loop with `Get_System_Time` (milliseconds)
  and divide by the time it took. NDIS.VXD (file offset B0DEh) runs 2^20 `LOOP $` and
  divides 100000h by elapsed ms * 1000, a divide by zero when no millisecond passed;
  ESDI_506.PDR (file offset 48BCh) runs 10^6 and divides 10^10 by the elapsed ms, an
  overflow at 0-2 ms. Both loops take about 0.21 ms on this host (natively, and so under
  KVM). With both loop counts raised to 8000000h in a copy of the image (about 28 ms),
  12 of 12 boots reached the desktop; the unpatched image, run alternately, 9 of 12 (and 5
  of 6 before). Why it does not fail every time (the elapsed time is mostly 0) is not
  known: a timer tick falling in the loop. Microsoft's fix for the same failure on AMD K6-2
  350 MHz and up (AMDK6UPD.EXE replaces NDIS.VXD) and the unofficial FIX95CPU (patches both
  drivers) apply to guests under KVM too. Nothing to fix in DOSBox-X: slowing LOOP down is
  not something KVM can do.
  **With `cycles=max` it now fails every time (2026-12-28):** 7 of 7 boots, since 65d9085f7 (the emulated time
  keeps up with the TSC during exits, which Linux needs): 0 of 4 boots worked with it, 4 of 4 with the version before.
  Low cycles make the loops take longer in emulated time. Boots that worked: `max limit 100000` 3 of 4,
  `max limit 60000` 9 of 10, `fixed 60000` 17 of 18 (then the error did not name NDIS, so probably ESDI_506.PDR),
  `fixed 30000` 22 of 22. Switching to automatic cycles on the desktop worked in 2 of 2 runs, a program there got 13 times
  faster. A restart of Windows needs the low cycles again. The help text of `core` says so.
- **3DNow! (cputype=k6_2, 2026-12-25):** current CPUs raise #UD for it, which goes to the guest without an exit.
  So a hardware breakpoint sits on the guest's #UD handler (up to 4 handlers are remembered, looked up in
  the IDT before each KVM_RUN). If the instruction was a 3DNow! one, the exception is undone and the normal
  core runs it and what follows, 400 instructions at a time while there is more 3DNow!. Limits: a guest that loads another
  IDT and runs 3DNow! without an exit in between (1 ms at most) gets the #UD; only debug registers the guest
  does not use are available.
  In long mode too (2026-12-26), with the 64-bit core. KVM ignores the guest's own breakpoints while DOSBox-X has some
  (KVM_GUESTDBG_USE_HW_BP), so DR7.GD is set: each MOV with a debug register exits and DOSBox-X runs it. The CPU clears
  GD with every #DB, also with one that KVM delivers to the guest: it is set again after each debug exit, and
  DOSBox-X delivers the guest's #DB itself.
- **The FPU state goes through KVM_GET_XSAVE and KVM_SET_XSAVE (2026-12-25).** KVM_GET_FPU and KVM_SET_FPU have no
  MXCSR and ignore the XSAVE header: parts with initial values were read as old values, and writes to them
  were lost. States saved before have MXCSR 0; loading takes 1F80h instead. Also, an EFER set with KVM_SET_MSRS
  has to go into kvm_run's sregs too, or the next KVM_RUN sets the old one again.
- **NMI (2026-12-26):** goes into the vCPU with KVM_NMI, which also holds back another one until the IRET. Before,
  DOSBox-X delivered it with an EIP that was not up to date and, since it never saw the IRET, only once.
- **Windows 3.1 standard mode (`win /s`) under EMM386 on the dynamic core** ended with "Ran out
  of CacheBlocks" partway through the test in October. Fixed by a later change: on 2026-12-27
  the version of 2026-10-26 failed the same test and the current one passed it, with
  dynamic_x86 and dynamic_rec, several CPU types and "dynamic core cache block size" 1 too.
  Which change it was is not known.
- [x] **Windows 95 with 16 MB** (`memsize=16`): a program in `WIN.INI` did not run under KVM (seen in October). Not
  so on 2026-12-28, with `cycles=fixed 60000` and `max limit 60000`: it runs once the message about the network adapter
  that is not there has been closed.
- [x] **Slow motion with high fixed cycles while the guest polls** (2026-12-28; found as "Starting Windows 95..." for 24-27 s
  with `cycles=fixed 200000`, now 4 s). A cycle is a nanosecond that the guest runs, the exits did not count, and
  `KVM_KeepUp()` was only for auto-adjusted cycles: 2 s of INT 16h polling took 24 s of the host with 200000 cycles, 105 s with
  1000000. Now with fixed cycles too, but only when the guest falls behind: what it ran ahead of the host's time, up to an
  emulated millisecond, pays for the exits first. (Charging each exit made FastDoom 5% slower at 60000 cycles.) Test:
  `src/tools/pictest/polltest.asm`. FastDoom, Doom, Quake, Cosmo, Duke Nukem 1, Keen 4, Windows 98 and
  Windows 95 (`fixed 30000`, 8 of 8 boots) are as before; late timer ticks (ticktest) too. The TSC against the PIT with
  200000 cycles (tscpit): 4.1 GHz, 14-17 before.

- [x] **Windows XP does not use DMA for the CD-ROM drive during Setup: by design of XP.** Its
  `atapi.sys` (SP3) checks mode page 2Ah (the function at 1AD10h) at 1DD72h, but skips the
  check and allows PIO only if the function at 21820h finds Setup running (the key
  `Services\setupdd`, or `SystemSetupInProgress` or `OobeInProgress` in `HKLM\SYSTEM\Setup`).
  The other two flags are a table of drives with bad DMA (Toshiba XM-1702B, XM-6202B, Kenwood
  and so on) and the registry list `DefaultPioAtapiDevice`. Checked in the graphical part of
  Setup on 2026-12-24: with `SystemSetupInProgress` set to 0 and the channel enumerated again,
  `MasterDeviceTimingMode` of the CD's channel went from 10h (PIO 4) to 2010h (Ultra DMA 2).
  Not tested: a completely installed XP.
- **Not tested with the queued mask writes**: Windows 2000, sound recordings compared.

## Next steps

31. **OS/2** once the floppy controller emulation is complete.
32. **The other open issues above.**

- [x] Loading a save state while a DOS program waits in Open Watcom's delay() failed in most runs. Not the KVM core:
  delay() reads the DOS time, for which `DOS_GetSystemTime()` runs INT 1Ah in a `DOSBOX_RunMachine()` of its own. The
  host's stack is not in the state, so a state saved in that call and loaded outside of it ended the shell's loop at
  once, and the other way round the program ended into a loop that nothing left. With KVM most of the time goes into
  callbacks, so it hit often. Now `DOSBOX_WhenSettled()` (dosbox.h) delays the hotkey, menu and BREAK until no such call
  runs, 100 ms at most (a second since 2026-12-29: a beep takes 300 to 500 ms, and 14 of 24 states were saved in the middle
  of one). Test: `src/tools/savestatetest`.
- [x] Left of it: a state of a program that waits for a key in INT 21h. It now holds the machine as it was just before the
  call, with what has been typed of a line (`DOS_RestartInputCall`, dos.cpp), and loading a state from outside of such
  calls leaves those of the replaced program with an exception (`DOSBOX_LeaveNestedCalls()`, dosbox.cpp).
- [x] SAVESTATE at a breakpoint (or after the debugger's hotkey or the agent's pause) in the middle of a nested call: the
  state is of exactly that stop. If the program's call can be done again (input calls that wait, the time and date calls,
  AH=06h/0Bh), its registers are in the state too, and `DOS_FinishLostCall()` does it again when the nested call returns.
  Others (screen output, disk delays, a second nested call in the first) still fit in the same call only: SAVESTATE says so,
  and loading them outside of a nested call is refused, unless `forceloadstate=true`.
- [x] Windows 98, seen on 2026-12-22 (settled image, cycles=max):
  - [x] Once "E_Exit: BIOS error: POST function called while in protected/vm86
    mode" during the start after a PIIX4 PCI to ISA bridge had been installed.
    Not seen again in about 40 starts with the bridge, nor in as many without.
    Possibly the kernel stack overflow by nested timer interrupts at very few
    cycles found on 2026-12-22 (see EMU10K1-TODO.md, Windows 98 on a busy host).
    Closed on 2026-12-29, reopen it if it comes back: 0 of 50 starts (26 with
    the bridge), 0 of 18 with 6 machines on 2 host CPUs, 0 of 8 with 300 to 1000
    cycles. The floor of the automatic cycles went from 200 to 2000 after it was
    seen (3b22770b7). That this was the cause is not proven: few cycles alone did
    not bring it back. 2 of the 68 starts did not shut down, see below.
  - [x] 3 of 64 starts (2 with the bridge, 1 without) had not shut down after
    150 s. **Not a DOSBox-X fault: a program crashes at the start, with the
    signature of Windows 98's missing TLB flush** (the image is not patched
    with patcher9x). In most failed starts Explorer stops at 015F:0040A067
    with exception C06D007E: its load of SHELL32.dll failed (error 31 or 11).
    That is the crash of 2026-12-19, which was gone with the flush added to
    Windows (0 of 720). The start is not stuck in the KVM core: the guest
    takes keys, and the error box waits for an answer.
    - It is more frequent on a busy host: 1 of 100 starts failed with a host
      load of 6, 18 of 180 with a load of 20 to 30 (16 cores). Why is not
      known.
    - Not a regression: 8 of 60 failed with c836df591 (2026-12-19), 5 of 60
      with d23348078, run at the same time.
    - Flushing the vCPU's TLB before every KVM_RUN does not help (4 of 35
      failed), as expected if Windows uses the page right after it maps it
      again, without an exit in between.
    - Not tested: an image patched with patcher9x under load.
- [x] Linux 6.18 measures its TSC too high on a busy host (up to 11.4 GHz instead of 3.99), and its clock and waits are then
  up to three times too slow. Found as a start that printed nothing in 60 s (pentium_iii, ACPI 2.0c, 256 MB, type=bt948),
  2026-12-29. It does not hang, and the SCSI card has nothing to do with it: a memory dump of two such starts has the messages.
  - The guest's TSC is the host's and goes on while the emulated time falls behind it. Linux compares it with the PIT and the
    ACPI timer.
  - 6 machines on 2 host CPUs: 2 of 16 starts measured 8.9 and 9.2 GHz. 3 or 20 machines on all 16: 0 of 144. Series with 4 to
    8 machines: 1 of 2052 starts too slow. With all kernel messages on the serial port 3.4 to 4.1 GHz, also on an idle host.
  - Not the cause: INT3 (the one that is counted is Linux's self-test).
  - Fixed 2026-12-29: `KVM_FollowTSC()` puts the guest's TSC where the emulated time is before a KVM_RUN (more than 0.2 ms
    off, never back to before the guest was left), and while the guest polls a port the time that the host ran something
    else counts as emulated time. The TSC alone was not enough: the host takes the CPU away within a KVM_RUN. All starts under
    overload finish, but still measure 2.6 to 6.1 GHz at worst. Quake, FastDoom, Windows 95, 98 and 10 are as fast as before.
- Linux sometimes measures the clock of the AC'97 card wrong at the start on a busy host ("clocking to 43059" instead of 48000),
  and all sound is then up to about 16% slow until the next start (2026-12-29: 2 to 7 of 30 starts, 5 or 6 machines at a time;
  0 of 6 on the normal core). Left as it is.
  - Cause: the host takes the CPU away within a KVM_RUN (one took 5061 us, 131 of them charged). The guest's TSC is ahead of the
    emulated time then, and `KVM_FollowTSC()` holds it back until both agree. Linux plays for 50 ms and compares the samples
    with its clock, which has lost those milliseconds. The TSC's rate is measured right.
  - Charging the time at once brings back timer interrupts back to back. Charging it bit by bit makes the guest slower after
    each interruption, and Linux can still measure in that time.
  - Way around it: the kernel option `snd_intel8x0.ac97_clock=48000`, then Linux does not measure.
- Windows 2000: playback had silences of up to 12 ms while Windows wrote files, with AC'97 and ES1371 (2026-12-29).
  - Cause: PIO disk writes. The hard disk offered 128 sectors per interrupt, and Windows moves a block within its interrupt
    handler (20 to 35 ms). Fixed in 9af4710bf: 16 sectors, about 3 ms.
  - Playbacks of 2.5 s with a gap, KVM: 16 of 60 before, 2 of 30 with 16 sectors, 0 of 20 with DMA. Normal core: 0 of 70.
  - DMA also avoids it: `pci bus master=piix4` in [ide, primary] and `pci isa bridge=piix4` in [dosbox].
  - PIO writes on KVM are 4 to 8% slower than with 128 sectors, reads are not. States with 128 sectors load and go on.
  - The gaps left (1 of 80 playbacks on a busy host, 2 of 80 with the emulator held on one CPU with other programs) come
    most likely when the host takes the CPU away during PIO writes: the two longer ones came when 35 and 67 ms were lost
    within 25 ms while Windows wrote 112 sectors, more than in 99.9% of the time. Not proven: up to 145 ms lost gave only
    one gap of 0.3 ms in 40 playbacks. Left as it is; charging lost time differently has other problems (see above).
- [x] Windows 98 (the test image, not patched with patcher9x) stopped at an empty desktop in 1 of 62 starts, both with and
  without `KVM_FollowTSC()` (2026-12-29). Most likely the known crash of Explorer from the Windows 9x TLB bug, about 1% of the
  starts, see TODO.md: in a saved state Explorer had ended (its task was freed, no icons), while the other tasks of Windows
  waited. What ended it was not to be seen any more.
