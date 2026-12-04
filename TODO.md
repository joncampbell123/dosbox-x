# DOSBox-X CPU emulation TODO

Remaining problems found by the CPU tests in doslib-ai `testing/cpu/ins`
(8086.EXE, 286.EXE, 286P.EXE, 386.EXE). The segment limit checks are in
`src/cpu/core_normal/seglimit.h` (normal and 286 cores), `src/cpu/core_full.cpp`
and `src/cpu/core_dyn_x86/decoder.h`. The simple core skips limit checks by
design, to stay fast.

## Segment protection

- Access through a null selector (DS/ES/FS/GS = 0 in protected mode) should
  raise #GP(0). 286P.EXE: "PM limits: access through null DS".
- The upper bound of an expand-down data segment with B=0 is FFFFh, not
  FFFFFFFFh. This needs the B bit of each segment in `Segs`. The KVM core
  syncs `Segs`, so coordinate the change with it. 286P.EXE: "expand-down mov
  ax,[FFFF]".
- Type checks on memory accesses: writes through a read-only data segment or
  a code segment, and reads through an execute-only code segment, should
  raise #GP(0) (#SS for SS). 286P.EXE: "PM selectors: write through code DS",
  "write through read-only DS".
- Set the accessed bit in the descriptor when a segment register is loaded
  (GDT and LDT entries). 286P.EXE: "PM entry: DLIM accessed bit", "PM
  selectors: accessed bits".
- Pushes done while an exception or interrupt is delivered, and during far
  CALL/RET/IRET in cpu.cpp, are not limit-checked. 286P.EXE: "Ring 3: pop
  past SS limit" gives #DF (08h) instead of #SS (0Ch) on the normal and full
  cores.
- The dynamic core does not check the stack limit on PUSH/POP. 286P.EXE:
  "Ring 3: push, expand-down SS" and "pop past SS limit" give #GP instead of
  #SS.
- The 286 core's string instructions still use the FFFFh "no check" limit
  value.
- The dynamic core's limit check exists only in the x86-64 code generator;
  the 32-bit x86 code generator has none.

## Instructions

- With cputype=8086 (no count masking), SHR r8/r16 by CL=33 gives the wrong
  flags (`src/cpu/flags.cpp`, lazy flags for large shift counts). 8086.EXE:
  30 SHR failures.
- Full core, cputype=386, 286.EXE: `MOV CS,AX` (8E C8) does not raise #UD,
  and MOVSW from [FFFF] does not raise #GP in real mode (string instructions
  are not limit-checked).
- cputype=286, 286.EXE: SMSW should return 1 in MSW bits 4-15 on a 286
  (DOSBox-X returns 0).
- cputype=286, 286.EXE: "Seg wrap: movsw from [FFFF]" reads the second byte
  from offset 10000h instead of wrapping to offset 0000h.

# PIIX3/PIIX4 emulation

- Well, now that enough is there for bus mastering, and you have the Intel
  datasheet documenting them, and you have old Pentium systems from the
  mid 1990s with those chipsets on the motherboard, why not flesh this
  emulation out to emulate the whole thing?
- IRQ/DMA routing (which assigned to PCI, which assigned to ISA)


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
  a busy TxRDY in the IRQ 4 handler drops XON/XOFF instead of waiting, the
  8251 settings are not reapplied when the SERIAL command replaces COM1,
  COM2 and up (8250/16550 expansion boards) are not emulated, and the 8251
  state is not in save states.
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

- Printer: LPRINT and LLIST output is dropped, LPOS is not checked, LFILES
  gives Syntax error (ROM: "Ok"). Output should go through INT 1Ah AH=30h
  (or a DOSBox-X printer), with the width [153A] and LPOS [1542].
- COPY (screen hard copy, ROM FD20:0008 through INT C0h) gives Syntax error
  (ROM: "Ok"). The COPY key (INT 05h) is not handled either.
- RS-232C: COM ON/OFF/STOP and ON COM GOSUB give Syntax error (ROM: "Ok"),
  OPEN "COM:", TERM (ROM: Missing operand without arguments) and the COM
  trap entries 073A-0745 are missing.
- MOTOR (cassette; ROM: "Ok") gives Syntax error; the cassette device
  (INT 1Ah) is not emulated.
- MON gives Syntax error; the ROM prints "Feature not available" through
  F758 (check).
- KINPUT gives Syntax error; the ROM shows a "?" prompt for kanji input.
- FPOS(n) gives "Feature not available" (ROM: "File not open" for a closed
  file; the DISK BASIC module implements it).
- MAP(x,y) gives "Feature not available" (ROM: returns a value, 1 for
  MAP(1,0)).
- Not yet compared with the ROM: DRAW (the ROM's own handler is an INT C6h
  error, but the ROM waited on it with the module loaded), the GP-IB
  statements (CMD, ISET, IRESET, POLL, RBYTE, WBYTE, SRQ) and IEEE, SEARCH,
  KEXT$, KPLOAD.
- CHAIN MERGE gives "Feature not available".
- The FILES output format is a guess; compare it with the ROM (names per
  row, the attribute marks, free space).

## Behaviour to check or finish

- PRINT USING: only the format parser was read in the ROM; rounding and
  `%` overflow output are not traced.
- WINDOW transform (482C/4843): the exact scaling and whether y is flipped
  are not traced.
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
- A few ellipse dots (CIRCLE with an aspect ratio) differ.

# PC-98 MS-DOS (IO.SYS) emulation: what is left

Notes in PC98-DOS.md (from MS-DOS 5.00A on ~/emu/pc98a/boot.dsk).

- INT DCh CL=14h: the 25-line spaced text mode (AX=10h/11h/8010h) works on
  PC-9821 machines in 5.00A (0000:045Ch bit 6, INT 18h AH=30h/31h). DOSBox-X
  does nothing.
- INT DCh CL=80h AX=0: partition counts and start sectors of hard disks are
  left at zero; only the logical drive counts are filled in.
- RSDRV.SYS is not emulated: INT DCh CL=0Ah does nothing, CL=0Eh functions
  0 and 1 only return 0 / store the parameters.
- The DA/UA list at 0060:006Ch is still the fixed A0h/90h list; it should
  follow MOUNT/IMGMOUNT, and CL=13h attributes (bit 7 two logical drives on
  one physical drive) and 0060:0038h/013Bh with it.
- The DOSBox-X shell echoes control characters raw on PC-98; COMMAND.COM
  shows them as ^X (seen with HOME/CLR, now mapped to the shell's HOME key).
- The CON driver (see PC98-DOS.md, "CON driver"):
  - the kanji code input mode (Ctrl+XFER/NFER when 0060:010Ch bit 1 is
    clear, 0060:0106h = FFh) is not emulated;
  - `ESC [ ? 3 h/l`, `ESC [ ? 5 h/l` and `ESC [ > 3 n` are not emulated;
  - the background colors used by `ESC [ 40-47 m` when 0060:05D6h bit 0
    is clear are not emulated;
  - slow scrolling (Ctrl+F9) only keeps the flag;
  - 09h moves the cursor in IO.SYS but DOSBox-X writes spaces;
  - a line feed in column 80 should keep that state;
  - the prefix quirks are not emulated (`ESC [ >` with a final that does
    not end the prefix leaves the sequence open in IO.SYS).
- The DOS kernel's own TAB expansion for INT 21h AH=02h counts columns
  itself (real MS-DOS) instead of following the cursor (DOSBox-X).
- The IO.SYS init code (entry 0060:44ECh) was only checked through the work
  area values it leaves; the rest of 0060:0000-01FFh is not set up.
- The INT entry hook at 0060:014Eh / 3B30h is not emulated.
