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
- Floppy mode bytes at boot: 0493h = 05CAh = FFh, 05CBh = 96h. BOOT writes
  05CAh = 0, which means 40-cylinder single-sided for 640KB drives.
- INT 18h AH=42h: with 0597h bit 7 the ROM switches between 640x480 at
  31kHz and 400 lines through AH=30h, which DOSBox-X does not. It keeps PRAM
  bytes 4-15 (DOSBox-X clears all 16 and sets LEN=3FFh), writes port 68h
  08h/09h (odd raster mask), stores 3 in 0597h for CH=00h, and on machines
  that boot the GDC at 5MHz (054Dh bit 5) switches the GDC clock.
- INT 18h AH=45h/46h (bit pattern write/read, pattern in ES) and AH=44h/4Ah
  are missing. AH=43h should write ports A8h-AEh. AH=47h-49h should keep the
  pattern cache 054Eh-0555h, the drawing mode in 054Dh bits 0-1 and the
  GRCG shadow 0495h-0499h, and turn the GRCG off afterwards. The ROM tests
  CH bit 6 alone for the second G-RAM half (also for CH=C0h); check that on
  real hardware before changing it. Figure types: above 2 is an arc, 0 or
  below a line. AH=4Dh: the ROM writes port 6Ah 07h, 20h/21h, 06h, 41h, only
  in 640x400 mode, updates 054Dh bit 2 and does not hide the cursor.
- The alternate INT 18h at F6A0 (0597h bit 7): AH=30h/31h, 30-row text and
  the AH=0Ah/0Dh/0Fh/10h/14h variants. AH=30h should update 0459h bits 0
  and 3.
- Boot values: 0480h bit 6, 0484h (CPU class), 0486h (CPU reset DX), 0400h
  bit 1, 0597h = 84h (DOSBox-X 86h), master PIC mask 7Dh and slave FFh at
  hand-over, INT 08h/09h/18h-1Ch vectors in segment FD80.
- Keyboard: a full buffer beeps (port 37h 06h, delay, 07h) unless 0500h
  bit 5 is set.
- Save states do not include the memory switches, their write enable or the
  INT 1Ch AH=01h calendar offset.
