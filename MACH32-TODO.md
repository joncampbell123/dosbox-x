# ATI Mach32 (ATI 68800-3) emulation

machine=svga_ati_mach32. Code: src/hardware/vga_mach8.cpp (shared with the Mach8, `mach32` flag),
the ROM services there too, written into the VGA BIOS by src/ints/int10_memory.cpp, the aperture in
vga_memory.cpp (VGA_StartUpdateLFB), the cursor line function in vga_draw.cpp.

Reference: "ATI Programmer's Guide to the Mach32 Registers" (REG688000-15, 1993),
`~/doc/ati/mach/ATI Programmer's Guide to the Mach32 Registers ... v1.5.pdf`.
Real BIOS images for comparison: `~/src/pcbox-roms/video/mach32/` (Mach32_ISA.BIN 1993, 64KB, paged;
"ATi Mach32 Graphics Pro ISA.BIN" 1992, 32KB).

Windows test: `~/emu/win311` (read only, run through `mount -t overlay`): Windows 3.1 with ATI's
Mach32 driver 31MACH.DRV (1995) + MACHW3V.386 + RADICAL8.DLL, SYSTEM.INI [DISPLAY] x_resolution,
y_resolution, CRTXSIZE, CRTYSIZE, bpp.

## How the driver finds the card (31MACH.DRV)

1. 52EEh (SCRATCH_PAD_0) bits 0-6: the ROM segment, C000h + n*80h.
2. Coprocessor test: 42E8h = 900Fh, 500Fh, then 8EE8h (SRC_X) = 5555h/AAAAh must read back at DAEEh
   (R_SRC_X) as 0555h/02AAh. Else the Mach8 test (96E8h read back at 96EEh). Neither: error MACHW3-16.
3. ROM: AA55h at offset 0 (error 18). 12EEh bit 0 = 0, or 52EEh bit 7 (error 19).
4. C000:006Ch Query AL=1 into its data segment, from 16-bit protected mode (error 30 on carry). VGA
   boundary 0-4 (error 23), memory size code 0-4 (error 24), aperture address (MB) and configuration
   (0 = the VxD's "virtual aperture", else linear), DAC support byte (0 = from the DAC type).
5. 70h AX=03FFh aperture on (error 29), 64h with the mode (error 28), 68h AX=1 (error 25).

## Stage 1: 8 bpp Windows (done)

- [x] Accelerator for machine=svga_ati_mach32, the Mach8 engine and display code with the VGA memory
      (vga.mem.linear, vmemsize 1/2/4MB, 1MB if not set). The VGA side is the 28800 code.
- [x] Mach32 registers: CONFIG_STATUS_1/2 (Mach32 layout: 16-bit ISA, VRAM, DAC type 2 ATI68875),
      MISC_OPTIONS (memory size), MEM_BNDRY, MEM_CFG, R_EXT_GE_CONFIG, MISC_CNTL/R_MISC_CNTL (EEPROM
      lines), R_SRC_X/R_SRC_Y, VERT_LINE_CNTR, CHIP_ID (0, the 68800-3 has none), SUBSYS_STAT MEM_SIZE.
      Cursor, overscan and the other write-only registers are kept.
- [x] ADVFUNC_CNTL and MEM_CNTL do not reset pitch and offset (the guide: "only mach8 will reset")
- [x] 18811-1 clock table (appendix E)
- [x] Linear aperture: MEM_CFG bits 0-1 (1MB with page bits 2-3, or 4MB), bits 8-14 location in MB.
      POST puts it on the first 4MB boundary above the RAM (at most 124MB), not enabled; service 70h
      AH=3 enables it with the size the setup chose (4MB).
- [x] ROM services 64h/68h/6Ch/70h: x86 code that calls a callback for the register writes and then
      does them with OUT (so that a VxD sees them), works in protected mode. CRT values from
      appendix D (60Hz modes). Query: header 19h bytes, mode tables 20h bytes, as appendix B.
- [x] ATI68875 registers behind EXT_GE_CONFIG bits 12-13, 8-bit DAC (bit 14) for 2EDh
- [x] Hardware cursor in 8 bpp. Found with the driver: the offset counts 4 bytes, HORZ_CURSOR_POSN is
      in pixels (the guide says 8 pixels), HORZ_CURSOR_OFFSET skips columns at the left but
      VERT_CURSOR_OFFSET leaves out rows at the bottom (the driver's 32x32 cursor is in rows 0-31,
      columns 32-63 with both set to 32)
- [x] 32KB BIOS (like the Mach8, MACHW3V.386 clears up to C7FFFh); ROM header 42h = 11h, 44h bit 6 clear
- [x] ATI's Mach32 BIOS as "vga bios rom image": the 64KB image is paged like the 28800's
- [x] Tested: Windows 3.1 at 640x480, 800x600, 1024x768, 1280x1024 (Program Manager, Paintbrush,
      full-screen MS-DOS prompt and back), also with Mach32_ISA.BIN. machine=svga_ati_mach8 with
      MACHW3.DRV still runs.

## Stage 2: 16 and 24 bpp

- [x] Display: EXT_GE_CONFIG pixel width, 16 bpp formats 555/565/655/664, 24 bpp in 3 or 4 bytes,
      RGB/BGR. While the accelerator shows 16 or 24 bpp, vga.mode is M_LIN15 (555), M_LIN16 (565, 655,
      664), M_LIN24 (3 bytes) or M_LIN32 (4 bytes), as the log and the debug overlay show it (it was
      M_LIN32 for all, so 65K colors logged as 32 bpp), and a line function of its own (vga_draw.cpp)
      converts every format to the 32 bpp output; CRT_PITCH counts 8 pixels in
      every depth (an assumption, the guide does not say for 24 bpp). The cursor in those modes:
      CURSOR_COLOR_0/1 blue, EXT_CURSOR_COLOR_0/1 green and red, "invert" inverts R, G and B.
      BIOS 64h sets 4, 16 and 24 bpp (EXT_GE_CONFIG, 8-bit DAC for 16/24). Test: M32HC
      (scratch, Open Watcom): sets 640x480 in each format through 64h/68h/70h, draws R/G/B/gray ramps
      through the aperture (INT 15h AH=87h) and a cursor with the four pixel values; all eight
      formats checked pixel by pixel. The -6's separate display width (bit 11) is not on the -3.
- [x] Drawing engine with 16-bit pixels: EXT_GE_CONFIG 16 bpp makes the engine draw 2 bytes per
      pixel (mach8_pixel_bytes; the 8514/A engine in vga_xga.cpp runs as M_LIN16 then, the GE offset
      still counts 4 bytes, the pitch 8 pixels). 16-bit colors and masks, host color data one pixel
      per word (DP_CONFIG LSB_FIRST: low byte first, else high byte first), color reads 2 bytes per
      pixel, polygon fill and monochrome sources on all 16 planes, logical mixes only, and the three
      compare functions of DEST_CMP_FN on R, G, B (in both engines). Not checked against hardware:
      the byte order without LSB_FIRST, the color pattern as 16 two-byte pixels, the 8514/A PIX_CNTL
      compare being replaced by DEST_CMP_FN in 16 bpp. The 8514/A read command stays 8 bpp only.
- [x] 24 bpp drawing: checked, 31MACH.DRV draws 24 bpp with the engine at 8 bpp (it stays there,
      EXT_GE_CONFIG 24 bpp does not change the engine)
- [x] Query: DAC support byte (18h, now as ATI's BIOS: see the Query layout item), mode table
      depths up to 24 (as appendix D allows for the mode and as the memory fits). Tested in Windows
      3.1 (SYSTEM.INI [display] bpp=16 or 24, Five6Five=0 for 555, the driver's default is 565):
      640x480, 800x600, 1024x768 in 16 bpp (555 and 565), 640x480 and 800x600 in 24 bpp; Program
      Manager, Paintbrush (filled rectangle, ellipse, line), full-screen MS-DOS prompt and back.
      Program Manager warns about memory for icons at 16 bpp with this many groups (GDI heap).

## Later

- [x] MEM_BNDRY write protection (VGA below, accelerator above the boundary; not for the aperture).
      Accelerator: both engines drop pixel writes below the boundary (mach32_accel_write_low). VGA:
      while the boundary is enabled, VGA_SetupHandlers puts VGA_Mach32Boundary_Handler in front of
      the VGA's handler (map, chained or planar, to know where a write lands in the memory); other
      cards and the Mach32 without a boundary keep their handlers. Reads are not limited. An access
      is checked by its first byte. Test: M32BN (scratch, Open Watcom): mode 62h banks below/above
      256KB (also a word write), 13h and 12h with boundary 0, 8514/A and extended rectangle fills
      through the 640x480 accelerator mode with GE_OFFSET 0, checked through the aperture, aperture
      writes below the boundary; 15/15 pass.
- [x] VGA side (vga_ati.cpp): 6-bit pages, AEh bits 0-1 write page bits 4-5, bits 2-3 read page
      bits 4-5 with dual paging (BEh bit 3); ADh bits 2-3 display start bits 18-19; text cursor
      address bits 16-19 (B0h bit 2, A3h bit 3, ADh bits 0-1); the extended register port and index
      offset through 3CEh 50h/51h (svga.gfx_index8 passes graphics controller indexes 10h and up to
      the ATI code, other cards still alias them to 0-0Fh). B6h and B0h: no change needed, ATI's
      Mach32 BIOS (Mach32_ISA.BIN) writes the same extended register values as the 28800 code uses
      in every mode (M32REGS dump of 23h-75h, 12h, 13h, 03h: identical to DOSBox-X's own BIOS).
      The start address counts 8 bytes in the extended 256-color modes (B0h bit 5) as on the 28800,
      so ADh bit 2 is 2MB there (not checked against hardware). Test M32VGA (scratch): pages 0, 16,
      63 and dual paging through the aperture, the port moved to 1E0h and offset 1, 12/12 pass;
      screenshot with the start at bit 18. BDh bit 2 (128KB pages): see the item at the end.
- [x] 4 bpp accelerator modes (EXT_GE_CONFIG pixel width 0): display (vga_draw.cpp line function,
      CRT_PITCH still counts 8 pixels), both engines (mach8_packed4: 4-bit colors and masks, the
      8514/A engine as M_LIN4, its RD_MASK rotation within 4 bits; not checked against hardware),
      the cursor's invert on the palette index, BIOS 64h, Query lists the
      modes that fit in 4 bpp (1280x1024 with depth 4 on 1MB). Pixel order as the CPU sees the
      memory (Mach32_Packed4Byte): each dword holds 8 pixels, bytes 0-3 pixels 0-1, 4-5, 2-3, 6-7,
      the even pixel in bits 0-3. Found from the glyph cache 31MACH.DRV writes through the aperture
      (it decodes only in that order), the same order as 86Box's Mach32 aperture code. The hardware
      cursor bitmap needs no change (checked with HWCursor4bpp=1). Tested in Windows 3.1 at 16
      colors: 640x480 (also 1MB), 1024x768 (also 1MB), Paintbrush, full-screen MS-DOS prompt and
      back. 1280x1024 with 16 colors: 31MACH.DRV stops with "Error MACHW3-99" on the 68800-3, see
      the item on the ASIC revision below. The Mach8's 16 colors are the 8514/A
      planes (MACH8-TODO.md), it has no packed 4 bpp.
- [x] Overscan (HORZ/VERT_OVERSCAN, OVERSCAN_COLOR): the four registers are in the CRTC sets (the
      guide: all overscan registers are in the 640x480 and 1024x768 shadow sets), writes go to the
      set SHADOW_SET selects, 8514 mode takes the shadow set's with LOCK_OVERSCAN (46EEh bit 6, only
      the Mach32 keeps it). The frame gets the border around the display (left/right characters of
      8 pixels, top/bottom lines), at most as much as the blanking time has (Mach8_GetTiming); the
      Mach32 line functions (vga_draw.cpp, one routine for 4/8/16/24 bpp) draw it in
      OVERSCAN_COLOR_8 through the palette in 4/8 bpp, OVERSCAN_RED/GREEN/BLUE_24 in 16/24 bpp.
      Not done: H_SYNC_DELAY, OSCAN_INV, double scan/interlace line counts. Tested with 31MACH.DRV's
      SYSTEM.INI [display] keys OVERSCAN_FLAG=1, OVERSCAN_LEFT/RIGHT/TOP/BOTTOM, OVERSCAN_COLOR8
      (8 bpp) and OVERSCAN_RED24/GREEN24/BLUE24 (16 bpp): the driver writes the primary set in ATI
      mode, the border is where and in the color set. Test M32OS (scratch): shadow set 1 with a
      border in 8514 mode, gone with LOCK_OVERSCAN cleared. Without overscan the pictures are
      unchanged (Paintbrush at 4, 8, 16 bpp and the Mach8 identical to before).
- [x] The Mach32 EEPROM (appendix C): 128 words with 8-bit addresses (a 93C56, address bit 7
      ignored), sent straight by ATI's Mach32 BIOS through MISC_CNTL and through 1CEh B3h (read
      command 1, 10, the word number; writes EWEN, ERASE, WRITE, EWDS). Default contents in the
      appendix C layout as DOSBox-X's own POST sets the card up: word 0 0001h, word 2 0910h (VGA
      color, 400-line text), word 5 000Ah (ALIAS_ENA, monitor alias 2), word 6 the 4MB aperture on
      the first 4MB boundary above the memory, words 8/9 800x600 and 1024x768 at 60Hz, word 7Eh VGA
      enabled, memory size, DAC type 2. The checksum (7Fh) stays 0, the guide does not say how it is
      formed and the BIOS does not read it. Own POST: EXT_GE_CONFIG monitor alias from word 5, the
      aperture location and size from word 6 (a location of 0 or below the memory top: the first
      4MB boundary above it), as ATI's BIOS does. "ati eeprom file" is 256 bytes on the Mach32.
      Test M32EE (scratch): all 128 words the same through MISC_CNTL, B3h/B7h and service 70h,
      default words, address bit 7, a write with ATI's bit sequence and one with service 70h; the
      file created with 256 bytes and, edited (word 6 = 0202h), the aperture at 32MB. All with
      DOSBox-X's BIOS only: the runs meant for Mach32_ISA.BIN lacked "vga bios use rom image", and
      with it ATI's BIOS never initializes (see the item below), so its EEPROM use is untested. Not done: the
      host data width and the CRT tables are used now, see the items at the end.
- [x] ATI68800-6 as "ati mach32 chip = 68800-6" (default 68800-3), still on the ISA bus (no PCI, no
      AX registers). CHIP_ID FAEEh 22F7h ("XX", revision 2, the value 86Box has for the ISA card;
      the -3 reads 0); ATI's BIOS turns bits 12-15 into the ASIC revision of the Query services, the
      own BIOS reports 2 (0 on the -3). Memory mapped registers with LOCAL_CNTL bit 5, which the own
      POST sets: the last 200h bytes of the aperture (1MB and 4MB; the guide's FFE00h is the end of
      the 1MB aperture, its figure has them at the top of 4MB, 86Box uses the aperture end for both),
      a dword per register in the low 16 bits, xxE8h ports in the first 100h bytes, xxEEh in the
      second, byte 1 the odd port; the rest of that page stays memory. EXT_GE_CONFIG bits 11/15 write
      the display or the drawing pixel size (both if neither); R_EXT_GE_CONFIG shows the display one.
      SHADOW_SET bits 8-9 send GE_OFFSET/GE_PITCH writes to the destination (1) or the blit source
      (2) registers, the ATI engine reads blit sources with those (the 8514/A commands do not).
      DEST_COLOR_CMP_MASK F2EEh (R/W, loaded by WRT_MASK writes) picks the compared bits; the 8 bpp
      compare now uses only the compared bits on both chips (the -3 the write mask, as the guide says;
      before it compared all 8). 8x8 mono pattern (PATT_LENGTH bit 7, bit 15 with MISC_OPTIONS bit
      10): row n in the low byte of pattern register 10h+n, bit 7 the leftmost, aligned to the
      screen as in 86Box. Mix 17h (S+D)/2 in 16 bpp on R, G and B in the EXT_GE_CONFIG 16 bpp format.
      Own POST: MISC_OPTIONS bit 11 (64-bit draw) with 2MB or more; block write (bit 10) stays off as
      it needs memory type 5 or 6. Block write, 64-bit fill and split transfer only change speed.
      Test M6 (scratch, unreal mode): CHIP_ID, LOCAL_CNTL, Query revision, MMIO dword/word/byte reads
      and writes of xxE8h and xxEEh registers in the 4MB and 1MB aperture, memory below them, MMIO
      off, separate pixel sizes, (S+D)/2 in 565, the 8x8 pattern, the compare mask, a far blit: all
      pass on both chips with DOSBox-X's BIOS, and the -3 results stay as before. The AX (PCI,
      PCI_CNTL, CONFIG_STATUS_1/2) came with the PCI item below; the aperture there follows the BAR
      (MEM_CFG). Not done: 512KB packed modes.
      Found on the way: the engine keeps WRT_MASK (and the other XGA_SetDualReg registers) in the
      width of the depth at the time of the write, a mask written in 8 bpp loses its high byte in
      16 bpp; the guide has them as 16-bit registers.
- [x] ATI's Mach32 BIOS (Mach32_ISA.BIN with "vga bios use rom image") runs now. Three things kept it
      from working:
      1. Its header says 48h blocks (36KB) and the file's checksum is 0 over 0-8FFFh, but DOSBox-X
         mapped 32KB, so the POST's checksum over C000:0000-8FFF failed and C000:0003 was never
         called (ROM page 9 not paged in at C000:6000, so the services returned at once with CF set;
         MEM_CFG 0). The paged ATI ROMs now show as much as the header says, at least 32KB: the
         Mach32 BIOS shows the 4KB at 8000h at C000:8000-8FFF (that page also ends with its number,
         8). The other 64KB ATI ROMs in pcbox-roms say 32KB, unchanged.
      2. Its DAC code (also run by Set Mode, 68h) reads CLOCK_SEL 4AEEh, switches to 8514 for the
         DAC access only if bit 0 is clear and back to the VGA afterwards. Bit 0 of the read is now
         the pass-through bit of the mode in use (ADVFUNC_CNTL bit 0 in 8514 mode), as in 86Box;
         before it was the stored CLOCK_SEL, and Set Mode ended in VGA pass-through.
      3. Load Shadow Set (64h) writes only to the shadow set, and Set Mode ends in ATI mode (it
         writes the saved CLOCK_SEL back), which shows the primary set. CRT register writes with
         SHADOW_SET 1 or 2 now update the primary set too (not the lock register), as 86Box's single
         set of live registers does; this fits the guide's "the primary registers are still updated
         when locked".
      Tests with ATI's BIOS: M32EE all pass, and an edited EEPROM (word 6 = 0202h) puts the
      aperture at 32MB with both BIOSes; M6 passes on both chips (ATI's BIOS, written for the -3,
      leaves LOCAL_CNTL bit 5 off on the -6, the test turns it on); M7 (scratch: 64h, 68h to 640x480,
      an engine fill) gives the same picture with both BIOSes. Windows 3.11 with 31MACH.DRV at
      640x480x8: Program Manager and a Paintbrush drawing pixel-identical with both BIOSes. The
      Mach8 with its own BIOS and with the Graphics Ultra ROM (mach8/BIOS.BIN) shows M7 right.
- [x] Query mode tables: byte 04h (maximum pixel depth) was the depth in bits (8, 16, 24); ATI's
      BIOS writes it coded as the EEPROM's CRT parameters, 0 = 8 bpp, 1 = 16, 2 = 24 (dumped with
      Mach32_ISA.BIN: 640x480 02, 800x600 02, 1024x768 01). ATI's FlexDesk Control Panel
      (MXXPANEL.EXE 3.54) reads it so and takes any other value as 8 bpp, so it greyed out 65K and
      16.7M colors. Now coded (4 bpp only modes as 0). Test: the panel offers 65K and 16.7M at
      640x480, and Windows 3.11 runs with it at 1024x768x16 (16.7M greyed there) and 640x480x24.
      Other differences of ATI's Query: memory size 03h (2MB) with vmemsize=4 where we give 04h
      (4MB; the panel reads 0 = 256K .. 4 = 4M, as the guide). The layout is ATI's now, see the
      Query layout item at the end.
- [x] PCI version of the Mach32 (68800AX, "ATI Graphics Ultra Pro PCI (mach32)"). With "enable pci bus"
      and "pci vga" on, Mach8_Setup registers a PCI device (pci_bus.cpp, PCI_AddSVGAMach32_Device) and the
      card becomes the PCI one; "ati mach32 chip" is ignored then (the 68800AX has the 68800-6 features).
      - PCI 1002:4158, class 030000h, command (I/O, memory), BAR 0 the 4MB aperture (mask FFC00000h),
        placed on the first 4MB boundary above the RAM. No expansion ROM BAR, no interrupt.
      - MEM_CFG: only aperture enable 0 / 2 (4MB), bits 15-4 read the BAR in MB; the aperture follows
        the BAR and the command register's memory bit (Mach32_PCIConfigChanged).
      - CONFIG_STATUS_1 bus type 7, CONFIG_STATUS_2 bit 13 (as 86Box), CHIP_ID 0017h ("AX"), ASIC
        revision 0, PCI_CNTL (22EEh) reads back. Query byte 0Eh = 7, aperture word at 14h-15h,
        aperture configuration 2 after POST.
      - Fixed with it: the BIOS services (C000:0064h-0070h, Mach32_WriteROM) took 200h bytes of the
        caller's stack for the list of port writes. Windows 95's ATI.VXD calls Set Mode in V86 mode
        with SS:SP near 0933:0038, so SP wrapped and the list overwrote memory at SS:FE38: Windows
        crashed or powered off (APM 5307h) on restart and on display settings changes. The list is now
        in the ROM image (mach32_rom_result), read through CS:, and the service uses 8 stack bytes.
      - Tested: Windows 95 (~/emu/win95, copy) finds the card by itself and installs atim32.drv /
        ati.vxd; after removing the Standard VGA entry the ATI driver runs (M_LIN8), restarts cleanly,
        changes to 800x600 without a restart, and High Color (16 bit) after a restart (M_LIN15). DOS
        tests M7, M9, EE pass. The open points of this item are done in the next one.
- [x] The PCI card's open points: 31MACH.DRV, ATI's PCI BIOS ROMs and the ATI68860.
      - Windows 3.1 with 31MACH.DRV on the PCI card: 800x600x16 (the win311 SYSTEM.INI), 1024x768x16,
        800x600x24; Paintbrush, full-screen MS-DOS prompt and back. 1024x768x24 stops with "Error
        MACHW3-600" with DOSBox-X's BIOS and with ATI's PCI BIOS alike: the driver does not offer it.
      - ATI's PCI BIOS (MACH32PCI.BIN 1993/10/13, intelopt_00000.rom 1994/3/17, both 32KB, PCIR for
        1002:4158, class 030000h) runs as "vga bios rom image": its Query reports bus type 7 (byte 0Eh),
        the aperture at the BAR (14h-15h) and aperture configuration 2, as the emulation chose them.
      - Fixed: a byte write to the odd port of a Mach8/Mach32 register (Mach8_WriteHi) took 0 as the
        low byte for most registers. intelopt writes F0h to 36EFh after its memory probe, which cleared
        the memory size in MISC_OPTIONS bits 2-3: its Query reported 512KB. Mach8_WriteHi now keeps the
        low byte of every register written there (8514/A CRTC, ROM_PAGE_SEL, ADVFUNC_CNTL, CRT pitch and
        offset, GE offset and pitch, the lock, SHADOW_SET, MISC_OPTIONS, LOCAL_CNTL).
      - ATI68860 (DAC type 5): ATI's PCI BIOS (read in MACH32PCI.BIN at 78B2h) sizes the memory with
        64KB pattern tests at the top of 4MB, 2MB, 1MB, and tries 4MB only if CONFIG_STATUS_1 bits 9-11
        (the DAC type; the guide p. 9-65 has MEM_TYPE in bits 4-6) read 5, the ATI68860, which needs the
        68800AX. So with the ATI68875 its Query says 2MB on a 4MB card (Mach32_ISA.BIN too). The PCI
        card now has the ATI68860 as in 86Box (Mach32_DACType): CONFIG_STATUS_1, Query byte 0Ch, service
        70h AL=2 CH, EEPROM word 7Eh. The ISA card keeps the ATI68875. Programming (guide appendix F):
        RS3:2 through EXT_GE_CONFIG bits 12-13 as with the ATI68875, the Graphics Mode Register GMR
        (20h-23h for 555/565/655/664, 40h/41h 24 bpp RGB/BGR, 60h/61h 32 bpp), then EXT_GE_CONFIG with
        the same format, which the display follows; the DAC's registers are kept, not interpreted.
        DOSBox-X's own BIOS offers 1024x768 in 24 bpp with the ATI68860, as ATI's PCI BIOS does
        (max_depth_68860). Now both PCI BIOSes report 4MB and 1024x768 up to 24 bpp.
      - Tests: M9 Query with the own BIOS and both PCI ROMs (4MB, DAC 5), Mach32_ISA.BIN on ISA
        unchanged (2MB, DAC 2); M32EE (word 7Eh against the DAC type of CONFIG_STATUS_1) on PCI with the
        own BIOS and MACH32PCI.BIN and on ISA; M6 on PCI (the AX's CHIP_ID 0017h, revision 0, the
        memory mapped registers at the BAR) and on ISA (-3 and -6); M7. Windows 95: True Color (24 bit,
        M_LIN24) after a restart with the ATI68860.
      - The ATI68860's own registers (GMR, OUTPUT_CLK_SEL, MUX control; appendix F: GMR at 2ECh with
        EXT_GE_CONFIG RS3:2 = 3, 20h-23h the 16 bpp formats, 40h/41h 24 bpp, 60h/61h 32 bpp) are kept but
        not used for the display, which takes the format from EXT_GE_CONFIG. Checked (2026-12-05, a
        temporary trace of the DAC register writes): ATI's PCI BIOS (POST, Query), 31MACH.DRV at 800x600x16
        under ATI's PCI BIOS (EXT_GE_CONFIG 006Ah) and Windows 95's ATI driver switching to True Color
        (403Ah) never select the DAC registers, so taking the format from GMR would break them all. Left so.
- [x] ASIC revision of the Query (byte 07h, service 70h AL=2 AL) from CHIP_ID as ATI's ROMs compute it
      (Mach32_ASICRevision, the same routine in Mach32_ISA.BIN and MACH32PCI.BIN at 5949h): CHIP_ID (02F7h
      if 0) shifted right by 2, ((AL & F8h) - B0h) & F0h, ORed with AH >> 2. The 68800-3 gives 0, the
      68800-6 2, the PCI 68800AX (0017h) 50h, which ATI's PCI BIOS reports; we gave 0 on PCI.
      31MACH.DRV and error MACHW3-99: with a 4 bpp desktop at 1280x1024 the driver requires the Query's
      1280x1024 mode to be interlaced (mode table byte 0Fh = DISP_CNTL bit 4), unless its byte E9h is set:
      by a revision of 2 and up (a 68800-6 or later) or by a SYSTEM.INI key (not looked up). Our 1280x1024
      is not interlaced, so the PCI card stopped there with revision 0. Tested: Windows 3.1 at 1280x1024
      in 16 colors on the PCI card and on the ISA 68800-6 (Paintbrush); the ISA 68800-3 still gets error
      99, as the driver intends for it. Windows 95 and Windows 3.1 at 800x600x16 on the PCI card as before;
      M6 (revision 50h on PCI, 2 / 0 on ISA) and the Query dump.
      The 68800-3 now has an interlaced 1280x1024, see the next item. The 4 bpp accelerator mode is still logged as M_LIN8: M_LIN4 is planar VGA memory in
      DOSBox-X, its memory handlers do not fit the Mach32's packed 4 bpp.
- [x] 1280x1024 87Hz interlaced for the 68800-3 in DOSBox-X's own BIOS (Query, Load Shadow Set): the
      guide's table D-18 (H_TOTAL C7h, H_DISP 9Fh, H_SYNC_STRT A9h, H_SYNC_WID 0Ah, V_TOTAL 8F8h, V_DISP
      7FFh, V_SYNC_STRT 861h, V_SYNC_WID 0Ah, DISP_CNTL 33h, CLOCK_SEL 2Ch = 80MHz), Mach32_Mode(3). The
      68800-6 and the PCI card keep the 60Hz non-interlaced mode. The display needed no change: the
      vertical registers count the lines of the frame (V_DISP gives 1024), it shows both fields as one
      frame, 1149 lines at 50kHz (logged as 43.52Hz, the frame rate; 87Hz fields). Tested: Windows 3.1 on
      the ISA 68800-3 at 1280x1024 in 16 colors (no more MACHW3-99) and 256 colors, Paintbrush; Query
      entries on the -3 (interlaced), -6 and PCI (not); M6 on -3/-6, M7 picture identical.
- [x] EEPROM timings in DOSBox-X's own BIOS (Mach32_Mode, Query and Load Shadow Set), as ATI's BIOS uses them
      (the guide, appendix C; ATI's code read in Mach32_ISA.BIN at 58CEh and 597Fh):
      - words 07h-0Ah (640x480, 800x600, 1024x768, 1280x1024): the highest enable bit picks a timing of
        appendix D (640x480 72Hz; 800x600 95/89Hz interlaced, 56, 60, 70, 72Hz; 1024x768 87Hz interlaced,
        60, 70, 72Hz; 1280x1024 87/95Hz interlaced). No bit: 60Hz, 1280x1024 as before (interlaced on the
        68800-3). The values are the guide's tables D-2 to D-19 (read from the page images; mach32_timings).
      - USE_STORED_PARMS (bit 1 for 640x480, bit 7 for the others) takes a stored CRT parameter table. ATI's
        BIOS finds it by words 1-2 of the seven tables (0Dh, 1Ch, ... 67h), which hold the VGA mode numbers
        it is for: 12h 640x480, 6Ah 800x600, 55h 1024x768 (the guide calls them reserved for 8514 tables);
        the offset in bits 15-8 is not used. It needs PARM_TYPE 1 (8514 parameters) and CRTC_USAGE 1, and
        gives words 3-9 (CRT registers) and the maximum depth (word 0 bits 11-9). No mode number for
        1280x1024 in ATI's BIOS (it never lists that mode), so none here.
      - Compared with ATI's BIOS through edited "ati eeprom file"s (M9 Query dump): stored tables for all
        three resolutions give the same CRT values and depths; the enable bits give the same timings except
        for sync positions a character or a line apart (ATI's BIOS converts timings of its own, kept in VGA
        form). Left as they are: ATI's BIOS lists a second entry (640x480 60Hz after another 640x480; the
        enable-bit timing after a stored table), drops a resolution whose USE_STORED_PARMS finds no table or
        whose only enable bit is 1024x768 66Hz ("not active"); we keep one entry per resolution (drivers take
        the first) and fall back to the enable bits or 60Hz.
      - Windows 3.1: 800x600x16 at 72.14Hz (50.35MHz), 1024x768x8 87Hz interlaced (44.9MHz, both fields as
        one 43.27Hz frame), Paintbrush. Default EEPROM: the Query unchanged; EE, M6, M7 pass.
- [x] EEPROM host data transfer width (word 5 bits 14-15) in DOSBox-X's POST, as ATI's BIOS sets MISC_OPTIONS
      (read back after Mach32_ISA.BIN's POST for each value): 0 (auto) and 1 (16 bit) 16_BIT_IO (bit 5); 2 (8
      bit) also HOST_8_ENA (bit 1), which the Query reports in byte 08h; 3 ("8 bit host data/16 bit other" in
      the guide) neither bit. Bit 7 (DLY_LATCH_ENA, memory timing only) is set as ATI's BIOS does. MISC_OPTIONS
      now reads as after ATI's POST except the memory size (ATI's BIOS finds 2MB with the ATI68875). Windows
      3.1 with value 2: the screens (Program Manager, Paintbrush with a menu open) pixel-identical to value 0.
      Found on the way: the scratch scripts' REALROM path (m7.sh, ee.sh, run2.sh) wrote ${ROMIMG...}
      literally since the PCI ROM tests, so those runs used DOSBox-X's BIOS. Repeated with ATI's ROMs loaded:
      EE passes and the M7 picture is identical with MACH32PCI.BIN and intelopt_00000.rom; 31MACH.DRV at
      1024x768x24 still stops with MACHW3-600 under MACH32PCI.BIN. The M9 Query dumps were not affected.
- [x] Query layout as ATI's BIOS (Mach32_ISA.BIN and MACH32PCI.BIN, the fill code at 9343h of the ISA ROM):
      - header 28h bytes and mode tables 22h (the guide: 19h and 20h), the rest zero.
      - bytes 10h-13h, shadow set 1 and 2 status: bits 0-3 the resolution from the set's H_DISP (1 640,
        2 800, 3 1024, 4 1280, else 5); bits 4-5 and the next byte the pixel format of the last Load
        Shadow Set (ATI keeps it in extended registers 82h/83h): AH bit 0 clear 8 bpp (03h), else 3 in
        bits 4-5 and AH with only the bits of its pixel width (00h 4 bpp, 03h 8 bpp, 05h + the 16 bpp
        format, 07h + 4 bytes/BGR). Checked with M10 (34 Load Shadow Set cases, each followed by the
        Query) against both of ATI's BIOSes: the same bytes except the two cases that load 1280x1024,
        which ATI's BIOS refuses (carry set; it has already stored the format then, 33h 03h).
      - Load Shadow Set with AL = 0 ignores AH (8 bpp), as ATI's code (5432h: xor ah,ah).
      - byte 18h, DAC support: bits 0-3 the 16 bpp formats (664, 655, 565, 555), 5 32 bpp, 6 BGR, 7 RGB
        (the earlier reading of bits 6-7 as 24 bpp in 3 and 4 bytes was wrong). From ATI's table by
        DAC type: EFh for the ATI68875, 00h for the ATI68860 (ATI's PCI BIOS gives 00h too).
      - mode table byte 05h bit 7 (PCLK/2) when CLOCK_SEL bits 6-7 are 1, and CLOCK_SEL bits 11-8
        (VFIFO_DEPTH) in byte 0Bh: not in appendix D, so ATI's values for the same timings (dumped for
        every EEPROM enable bit: 2 up to 32MHz, 3 up to 45MHz, 4 at 50MHz, 5 at 65MHz, 6 at 75MHz;
        1280x1024, which ATI's BIOS never offers, 6). A stored CRT table gives its own word 9 whole
        (ATI's BIOS ignores word 2, VFIFO_24/VFIFO_16). Load Shadow Set writes CLOCK_SEL with it.
      - Result: the whole Query the same as ATI's BIOS (ISA and PCI) except the memory size byte with
        the ISA BIOS, the 1280x1024 entry and the sync positions noted for the EEPROM timings.
        Windows 3.1 800x600x16 on the PCI and the ISA card: screens pixel-identical to before; EE, M6,
        M7 pass.
- [x] VGA: BDh bit 2, 128KB CPU addressing (the guide, ATI3D and ATI32; WHATVGA: 28800-5 and later), on the
      Mach32 and the VGA Wonder XL/XL24: the window is A0000h-BFFFFh and the B2h page numbers (and AEh bits
      on the Mach32) count 128KB (ATI_128KWindow, vga_ati.cpp; VGA_SetupHandlers). Taken for the memory maps
      0 and 1 of GR06 (A0000h, 128KB or 64KB); B0000h/B8000h text maps stay as they are. The 28800-4 cards
      (VGA Wonder Plus, the Mach8's VGA) ignore the bit. Not checked against hardware. Test M11 (scratch):
      mode 62h, BDh bit 2, pages 0-3 written at A000h and B000h, read back in 128KB mode and through the
      eight 64KB pages: passes on the Mach32 (PCI and ISA) and the VGA Wonder XL; the VGA Wonder Plus keeps
      64KB pages. EE, M7 and Windows 3.1 unchanged.
- [x] The other Mach32 BIOS images in pcbox-roms/video/mach32, on the ISA card ("vga bios rom image"):
      "ATi Mach32 Graphics Pro ISA.BIN" (1992-09-21), MACH32ISA.VBI (a separate 32KB build of the 1993-10-14
      ISA BIOS, without the paged upper half of Mach32_ISA.BIN) and MACH32VLB.VBI (1992-09-07, "LOCAL BUS ATI
      ULTRA PRO"). The first two never write MISC_OPTIONS (only read it, 36EEh) and report its MEM_SIZE_ALIAS
      in the Query: with the power-on value 0 they took the card for 512KB (Query byte 0Bh 01h, 640x480 in 16 bpp
      at most). MISC_OPTIONS now powers on with wait states (the guide: "enabled on power up") and the installed
      memory size (Mach8_Setup); they find 4MB and offer the depths of the later BIOS. The VLB BIOS probes and
      writes it itself.
      - Aperture with these two: they never set MEM_CFG's address (bits 15-8; the 1993 BIOS takes it from EEPROM
        word 6), but service 70h AH=3 (not in the guide; AL=0 off, else the low byte from EEPROM word 6 bits
        0-3) enables it. 31MACH.DRV calls it, MEM_CFG becomes 0002h (4MB at address 0), the aperture stays off
        (an ISA aperture at 0 would sit under the system memory) and the driver draws into RAM: garbage, the
        hourglass stays. As on a card with an EEPROM written for a later BIOS; with word 6 = 0 (aperture off)
        the driver uses the VGA window and Windows 3.1 800x600x16 is pixel-identical to DOSBox-X's BIOS. Left so.
      - Tested: M9 Query (all three), M7 (the same picture under all three), Windows 3.1 800x600x16 (the VLB BIOS
        with the default EEPROM, the other two with word 6 = 0: screens pixel-identical). The 32KB ISA build
        lists 640x480 three times (72Hz twice, then 60Hz): it reads the same EEPROM words as Mach32_ISA.BIN
        (traced) and lists them so also with erased (FFFFh) CRT tables, so it is that BIOS's own list.
- [x] ATI's Mach32 DOS tools (the user's ~/emu/dostest/box/ati-mach32: C-INFO, TEST, INSTALL, SCRN_ADJ, VVESA, VGRAF,
      DPMS; UTILITY.LZH unpacked), run on DOSBox-X's BIOS and on ATI's (MACH32PCI.BIN, Mach32_ISA.BIN):
      - C-INFO: "BIOS Rev 0.0 (  )" came from ROM bytes 4Ch-4Dh (revision) and the date at 50h, now 1.4 and
        ATI's dates (PCI 1993/10/13, ISA 1993/10/14). "VGA ROM Configuration set to 8 bits" is ROM byte 42h bit 0,
        clear in ATI's PCI BIOS (patched into MACH32PCI.BIN it shows the line), so clear on the PCI card. Now the
        same as ATI's BIOSes on both buses except our 1280x1024 entry (ATI's BIOS lists none, noted above).
      - TEST.EXE "V=030Hz" for 640x480: its own formula, clock / (H_TOTAL * V_TOTAL) with the raw 8514 V_TOTAL
        (418h), the same with ATI's BIOS (code at A29h/B5Dh of the EXE).
      - TEST Component/Other tests, failures and causes (TEST writes ERRORLOG.ATI with the failing value):
        ROM checksum: the BIOS services keep their port write list in the ROM image (Mach32_ROMCall), now the
        checksum byte is corrected after each call. DAC: 2EBh (and 3C7h) read back only bit 0 (the guide, page
        5-14: 1 after a write to 3C7h, 0 after 3C8h); TEST wants 0 after writes, 1 after reads. EEPROM ("BIOS
        Services EEPROM Test"): the low byte of the sum of all 128 words must be 0, word 7Fh of the default
        EEPROM is now the 16-bit complement (how INSTALL forms it is not known; failed with ATI's BIOS too).
        Read/Writable Registers: TEST's tables (EXE data 1D92h-1E2Fh) give the read-back widths, CUR_X/CUR_Y 11
        bits, ERR_TERM 16, MAX_WAITSTATES 9 bits (16 on the PCI card), PATT_DATA_INDEX 6 bits on the 68800-3
        (5 on the -6 and PCI), R_MISC_CNTL FF0h, R_SRC_X/Y 11 bits. All four now pass on PCI and ISA (-3, -6);
        FIFO Integrity, Passthrough, Screen Memory Integrity, Aperture (Random) passed before.
      - Read commands in 4 and 16 bpp (TEST's "Data not ready": GE_STAT DATA_READY never set): XGA_StartReadback
        only ran in 8 bpp. 4 bpp gives one pixel in each byte (as host data writes), 16 bpp one in each word.
      - FILL_RECT_VPIX/VNIB with host data were not drawn: now one pixel each down the columns (an assumption;
        TEST writes BKGD_COLOR after them, which ends the host data).
      - TEST's screens (8 bpp main screen, 4 bpp) pixel-identical before and after, PCI and ISA; EE and M6 (-3, -6)
        pass.
- [ ] TEST.EXE draw engine tests: "Draw sequence failure" in 4, 8 and 16 bpp DrawOps and "Data not ready" in the
      EngineStateRegisters tests. The DrawOps tests draw lines, short strokes, polygon lines, rectangles, blits
      with arithmetic mixes, then fold 1024x1024 into an 8x8 block with D+S blits (mix 13h) and compare it (8 bpp:
      read 2CE9h, ATI wants FDD1h), so one wrong pixel anywhere fails; without a real card's result the operation
      cannot be found. EngineStateRegisters: after two CMD 0000h (NOP) TEST waits for DATA_READY and reads
      PIX_TRANS; what the Mach32 gives there is not in the guide. Also seen: blits with a PIX_TRANS mix source and
      no host data ("DrawPattern: Wants data from PIX_TRANS register", 0 used). The 640x240 picture seen during the
      sequences was the DISP_CNTL Y_CONTROL problem below.
- [x] TEST.EXE Status (About, Configuration, Installed Modes): the same as with ATI's PCI BIOS (only 1280x1024 is
      greyed out there, ATI's BIOS has no such mode). Aperture (Sequential): passes.
- [x] TEST.EXE Draw Speed quit to DOS with a dark palette (the prompt invisible until MODE CO80). It times CMD 42F3h
      (a rectangle fill) 16 times with PIT counter 0 from the command until GE_STAT GE_BUSY clears (code at 43D5h,
      idle wait at 1900h) and divides by the sum of the times/16 (7B48h): 0 with an engine that is never busy, a
      divide error, its INT 0 handler exits. Now GE_BUSY (and EXT_GE_STATUS GE_ACTIVE) stay set after an operation
      for 20ns per byte written (an estimate, 50 Mpixels/s in 8 bpp; no card to measure): "Average engine speed:
      24.93 Mpels/sec". What a real Mach32 gives here is not known.
      - The picture was 640x240: TEST sets 640x480 in shadow set 1, writes DISP_CNTL 20h/60h (enable/reset, Y_CONTROL
        0) and then CLOCK_SEL, which (the guide) switches to ATI mode and the primary set. Y_CONTROL 0 is SKIP_1_2,
        "only used in min mode" (V_DISP), and the 68800-6 does not support min mode (MEM_CNTL): on the -6 and the PCI
        card it now counts as SKIP_2. The 68800-3 keeps SKIP_1_2 (TEST on an ISA -3 still shows 240 lines; whether
        a -3 with more than 512KB counts SKIP_1_2 is not known).
      - Regression: TEST screens, M6 (-6, ISA -3), EE, VGRAF and Windows 3.1 800x600 (pixel-identical to the
        build before) unchanged.
- [x] The other tools of the set (compared with ATI's MACH32PCI.BIN where it runs):
      - VVESA 2.22 + VESATEST 1.4: the same mode list as with ATI's ISA BIOS. ATI's PCI BIOS lacks 108h (80x60
        text): VVESA lists it when BIOS byte 484h is 3Bh after its 8x8 font load (code at 6F3h), so that is ATI's PCI
        BIOS, not the emulation.
      - VGRAF 1.04: drew nothing in any mode. It waits for EXT_GE_STATUS (62EEh) to read 0 (code at 3436h in the
        EXE); bit 14 (EE_DATA_IN) read the EEPROM DO pin as 1 while the EEPROM was not selected. Now 0 unless it is
        selected (a 93C46 drives DO only with CS high). Then 16 bpp showed only the low byte of each pixel: VGRAF
        sets WRT_MASK to FFFFh in 8 bpp and draws in 16 bpp later, and the colors and masks were cut to the depth
        at the time of the write. They are 16-bit registers in every depth now (pixel writes still use the
        depth's planes). Targa 24 bpp (raw and RLE, through the aperture), colormapped (8 bpp) and 16 bpp 565
        (CMD 5371h, a word per pixel): the same pictures as with ATI's BIOS.
      - DPMS 1.2: standby (V_DISP 0, one line) made VGA_SetupDrawing take a 333-line "upper lines blanked" skip
        from a 1-line display, the height wrapped around and the emulator used up the host memory (12 GB in
        seconds, a crash in MakeAspectTable); the skip is now limited to the display (generic VGA code, any guest
        could do this). Suspend and off set V_SYNC_STRT to FFFh, past V_TOTAL: no vertical retrace, and the wake
        code waits for one in 3DAh before it restores the timing, so the screen never came back. Now a retrace at
        the end of the frame when the accelerator's sync is outside it (that the card's VGA status keeps showing
        retrace is an inference from DPMS). Standby, suspend and off wake on a key with both BIOSes.
      - INSTALL 2.4: menus, power-up configuration saved to the EEPROM (NEC 4D): INSTALL makes the 16-bit sum of
        all 128 words 0, the formula used for the default EEPROM. VGA color mode tests: differences to ATI's BIOS
        only in the glyphs (ATI's own fonts) and where the scrolling tests were when the screenshot was taken.
        SCRN_ADJ only runs from INSTALL (Monitor Type, Custom ..., a resolution, a refresh rate).
      - SCRN_ADJ: the 640x480 72Hz entry said "48 Hz 640x480 Screen Adjustment" (ATI's PCI BIOS: 72 Hz).
        INSTALL writes 1CEh index BAh = 01h itself before it runs SCRN_ADJ; SCRN_ADJ gets the CRTC values and 3C2h
        from INT 10h AX=1212h BX=5506h, writes them, and works out the rate from them. ATI's Mach32 BIOS returns
        and sets a 72Hz table for modes 11h, 12h and 62h when BAh bit 0 is set (code at 11ECh, tables at the
        parameter table + A00h/A40h/A80h; POST copies EEPROM word 7 bits 0-2 to BAh bits 0-2, code at 270h). Our
        BIOS does the same now; BAh bits 0-2 come from EEPROM word 7 (0 by default, 60Hz as before). What BAh bits
        1-2 select is not known (the PCI BIOS tests bit 1 in other places).
      - The Mach32's VGA clock: ATI's BIOS sets BEh = 00h for the standard modes and BEh = 10h, B9h bit 1 clear
        for 72Hz, which gives 28.32MHz and 32MHz from the Mach32's 18811-1 table only with BEh bit 4 not inverted
        (the 18810 decode of the 28800 gave 48.77MHz and 110Hz for ATI's 72Hz mode). The Mach32 now decodes it so
        and our mode sets write BEh bit 4 flipped there: all our extended modes keep their clock (40MHz is
        39.91MHz on the 18811-1). The 75 Hz entry is an accelerator mode, the same as with ATI's BIOS.
      - Regression: TEST screens, M6 (-6, ISA -3), EE, VGRAF and Windows 3.1 unchanged.
      - INSTALL "Set Current Video Mode/Configuration" (EGA color/mono, CGA, Mono Text 720x350, MDA 720x348, MDA
        640x400, 132x25, 132x44, 80x50; then DIR in DOS): CGA and MDA 640x400 gave 720x400 text (ATI's BIOS:
        640x400). INSTALL writes 1CEh index B1h = 04h (CGA) or 05h (MDA 640x400) and sets the mode; ATI's mode set
        keeps B1h bits 0 and 2 (it ANDs B1h with 05h, code at 1671h) and its table lookup takes parameter table
        entries 9, 0Ah (modes 0/1, 2/3) and 8 (mode 7) with bit 2: 8-dot characters, 25MHz, 400 lines, no line
        graphics. Bit 0 comes first for modes 0-3 (EGA emulation, entries 0-3 by the EGA switches), bit 2 first for
        mode 7. Our BIOS does this now on the Mach32 (8x16 font only, i.e. 400-line text, the common case; ATI's
        BIOS ignores the 200/350/400 line choice there). The SVGA mode hook can now return the sequencer 1 value
        for the end of the mode set (VGA_ModeExtraData::seq1), the generic code wrote the 9-dot value back. All
        nine entries give ATI's screen sizes; what B1h bits 0/2 do in the hardware itself is not known.
- [x] The box's Windows 3.1 driver MACH.DRV 2.4 (Sep 1994, disk2 WINDOWS MACHS.LZH, with MACH.386/MACHVDD.386; the
      win311 image has the later 31MACH.DRV): installed in a separate overlay (SYSTEM.INI display.drv=mach.drv,
      WIN.INI [Mach] ScreenSize/DesktopSize/PixelDepth). Paintbrush with strokes in 640x480x8, 800x600x8,
      1024x768x4: pixel-identical to ATI's ISA BIOS; 1024x768x8, 800x600x16, 640x480x24: pixel-identical to ATI's
      PCI BIOS (ATI's ISA BIOS on this PCI setup quits Windows there, the aperture setting noted above).
      1280x1024x8 works with ours (ATI's BIOS has no such mode).
- [x] Lotus 1-2-3 2.4 (~/emu/dostest/box/lotus123-24-1992, a copy) with ATI's driver: INSTALL "Install Device
      Drivers", Lotus 1-2-3, A: = disk2, "version 2.01, 2.1 & 2.2", C:\123 copies LOTUS23B/33B/37B.DRV; then
      Lotus INSTALL Change Selected Equipment, Add New Drivers to the Library (from a drive root), Modify the
      Current Driver Set, Text Display LOTUS33B.DRV 132x44, save 123.SET. 1-2-3 (Wysiwyg add-in moved away, else
      it runs in 640x480 graphics, also the same as with ATI's BIOS) shows 1056x352 132x44 text with both BIOSes,
      differences only in the clock, the mouse cursor and the glyphs.
- [x] Adapter Interface (disk3 HDIPCDOS AI.LZH): HDILOAD 2.3 and DEMOAI 1.10 640/800/1024 (palette charts,
      Return switches palettes) pixel-identical with ATI's BIOS, on the Mach8 as well. HDILOAD writes engine
      registers and repeats that until 86EEh reads 0 (was FFFFh, not readable: a hang), so 86EEh reads 0. On
      the Mach8 it reads 42EEh (MEM_BNDRY, Mach32 only) and writes bits 3:0 to CRT_OFFSET_HI/GE_OFFSET_HI (both
      are on the Mach8 too, the guide), FFFFh put the picture at 768K: the Mach8 reads 0 there (86Box: its
      MEM_BNDRY latch). 1280 needs more memory than the 1MB modes here, not tried.
- [x] CRYSTAL fonts: INSTALL "Install CRYSTAL Fonts" unpacks GSFONTS.LZH into C:\GSFONTS (and offers a
      SET GSFONTS= in AUTOEXEC.BAT); WIN.INI [Mach] CrystalFonts=on (8 bpp). Text was missing with both BIOSes.
      MACH.DRV draws each glyph 4x oversampled: outline into plane 3 (8514 engine, WRT_MASK 08h, mix NOT D),
      polygon fill type A with RD_MASK 08h and WRT_MASK 84h, then the extended engine sums 4 columns at a time
      from plane 2 (DP_CONFIG 2271h, RD_MASK 04h, mix 07h then 1Bh with color 11h) into off-screen coverage
      values, and subtracts them from the screen (7011h, mix 18h, WRT_MASK F0h). The 8514 polygon fill used the
      rotated RD_MASK of "source selects mix" (bit n+1 = plane n) and found no outline: it now uses RD_MASK as
      is. Anti-aliased text in 800x600, the same as with ATI's BIOS (pixel-identical).
- [x] Word 5.5 and WordPerfect 5.1 (disk3 WORD: WORDRVRS.LZH has WRD5-54B.DRV and WRD5-55B.DRV for Word, copied
      over SCREEN.VID, and WP5-54B.VRS for WordPerfect's View Document). Word in 800x600 (37 lines) and
      1024x768, WordPerfect "ATI VGA Extended Mode" 1024x768: the same with ATI's BIOS, apart from its ROM font. With
      ATI's BIOS, Word in 1024x768 showed the top of the screen again in the lower part: its mode 55h is a plain
      planar mode (CRTC 01h = 7Fh, offset 40h, 768 lines), 96KB a plane, with B6h bit 0 (ATI36 "CRTC display
      address counter enable", the guide), where our own BIOS uses the 28800's B3h bit 6 (two planar addresses a
      character clock). That bit now clears compatible_chain4 in the 16-color planar modes on the Mach32: no 256KB
      wrap for the picture or the CPU pages. ATI's BIOS sets it in the standard VGA modes as well, so those do not
      wrap at 256KB on the Mach32 either.
      - WordPerfect's own 8514/A driver (8514A.VRS, with HDILOAD from AI.LZH): View Document the same with both
        BIOSes, and on the Mach8.
- [ ] Not tried: the other application drivers (ACAD, 3D Studio, AutoShade, Symphony, MicroStation, OS/2 PM, HDI,
      Video for Windows TIMEWARP; the programs are not here).
