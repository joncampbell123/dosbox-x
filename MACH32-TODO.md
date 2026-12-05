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
- [x] Query: DAC support byte (18h) CFh (all 16 bpp formats, 24 bpp in 3 and 4 bytes), mode table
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
      screenshot with the start at bit 18. Not done: BDh bit 2 (128KB pages).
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
      back. 1280x1024 with 16 colors: 31MACH.DRV stops with "Error MACHW3-99" (no description),
      also with ATI's BIOS (Mach32_ISA.BIN), not looked into. The Mach8's 16 colors are the 8514/A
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
      host data width (word 5 bits 14-15) and the CRT tables in the own BIOS.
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
      pass on both chips with DOSBox-X's BIOS, and the -3 results stay as before. Not done: the AX
      (PCI, PCI_CNTL, APERTURE_BASE/CNTL), CONFIG_STATUS_1/2 differences, 512KB packed modes.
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
      Other differences of ATI's Query left as they are: header 28h and mode tables 22h bytes,
      DAC support byte EFh (we give CFh), flags byte 05h 80h (PCLK/2) at 640x480, CLOCK_SEL high
      byte set, and memory size 03h (2MB) with vmemsize=4 where we give 04h (4MB; the panel reads
      0 = 256K .. 4 = 4M, as the guide).
- [ ] PCI version of the Mach32 (68800AX, "ATI Graphics Ultra Pro PCI (mach32)"), so that Windows 95
      sees the emulation as that card and sets it up through Plug and Play, faster than its legacy
      detection, when the PCI bus and PCI VGA are enabled ("enable pci bus", "pci vga"). Windows 95's
      MSDISP.INF (WIN95 CABs on ~/emu/win95/"Windows 95.iso") lists PCI\VEN_1002&DEV_4158 with the
      same [ATI32] install section (atim32.drv, ati.vxd) as the ISA card (*PNP090A) and the EISA one
      (*ATI4402). Today only the S3 and the DOSBox Integrated Graphics register a PCI VGA device
      (pci_bus.cpp, PCI_AddSVGAS3_Device / PCI_AddSVGADOSBoxIG_Device), the Mach32 is always ISA.
      To do:
      - a PCI VGA device for machine=svga_ati_mach32 (maybe an option, e.g. "ati mach32 bus = isa |
        pci", or follow "pci vga"). 86Box (mach8.c, mach32_pci_read/write) as a reference: vendor
        1002h, device 4158h, class 030000h (VGA), command register (I/O, memory), BAR 0 the memory
        aperture (its address in bits 31-22 for 4MB), expansion ROM BAR (30h), interrupt pin A.
      - the aperture placed by the PCI BAR (MEM_CFG / the BIOS on ISA), with the PCI LFB alignment
        rules of vga.cpp (S3_LFB_BASE) in mind; the 86Box PCI card also has a PCI control register
        at 22EEh (bit 7 maps the registers into the aperture, as LOCAL_CNTL bit 5 on the 68800-6).
      - CONFIG_STATUS_1 bus type and Query byte 0Eh for PCI (the guide lists 7 as reserved; check
        what ATI's PCI BIOS reports), the ATI68860 DAC that 86Box ties to the PCI card, and whether
        the PCI chip has the 68800-6 features (CHIP_ID).
      - ATI's PCI BIOS: pcbox-roms/video/mach32/MACH32PCI.BIN and intelopt_00000.rom (86Box's PCI
        ROM path), 32KB each: check that they run (PCI BIOS calls, the PCI data structure "PCIR").
      - Test: Windows 95 (~/emu/win95) finds "ATI Graphics Ultra Pro PCI (mach32)" without the Add
        New Hardware detection, and 31MACH.DRV / Windows 3.1 still work with the PCI card.
