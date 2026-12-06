# ATI Mach8 (machine=svga_ati_mach8) — plan and status

The machine is an ATI Graphics Ultra: a 28800-4 VGA (`vga_ati.cpp`, 512KB) plus the Mach8
(ATI 38800-1) 8514/A compatible accelerator with 1MB of its own memory (`vga_mach8.cpp`). The
monitor shows the VGA or the Mach8 ("passthrough"). The 8514/A drawing engine is the S3 8514
compatible engine in `vga_xga.cpp`, pointed at the Mach8 memory.

References: ATI "Programmer's Guide to the Mach32 Registers" (REG688000-15, `~/doc/ati/mach`, a scan without text,
readable with tesseract; chapter 9 is the extended engine), WHATVGA `8514A.TXT` (8514/A registers), "ATI Technologies Super VGA Chipsets"
(`~/doc/ati/vgawonder`, Mach8 xxEEh registers). ROMs: `~/src/pcbox-roms/video/mach8/BIOS.BIN`
(ATI Graphics Ultra BIOS, 28800-4 VGA, 1992), `11301113140_*.BIN` (8514/Ultra, Mach8 only, 8KB).

Test program: `M8T [640|1024]` (scratch, Open Watcom): detects the 8514/A (ERR_TERM read back),
sets the IBM 640x480 or 1024x768 interlaced mode, loads the palette through 02EAh-02EDh, draws
rectangles, lines and a BitBlt.

## Stage 1 — done

- [x] Machine: 28800-4 VGA + 1MB Mach8 memory, ROM header ('4', 8514/A on board)
- [x] 8514/A CRTC 02E8h-22E8h, ADVFUNC_CNTL 4AE8h (passthrough, 25.175/44.9MHz), DISP_STAT,
      SUBSYS_CNTL/SUBSYS_STAT, DAC 02EAh-02EDh (shared with the VGA DAC)
- [x] Display: the Mach8 framebuffer replaces the VGA picture while passthrough selects it
      (timing from the 8514 CRTC, 8bpp, pitch 1024 or the ATI CRT pitch), DAC without the VGA
      attribute controller
- [x] Drawing engine: S3 8514 engine on the Mach8 memory; CUR_X/Y, step, ERR_TERM (16 bits),
      MAJ_AXIS_PCNT read back
- [x] ATI mode display: CLOCK_SEL 4AEEh (passthrough, 18810 clock), CRT pitch/offset 26EEh/
      2AEEh/2EEEh; engine pitch/offset 76EEh/6EEEh/72EEh; CONFIG_STATUS_1/2 12EEh/16EEh
- [x] Tested: M8T 640x480 and 1024x768 with DOSBox-X's BIOS and the Graphics Ultra BIOS
      (identical), back to VGA text

## Stage 2 — in progress

Windows 3.1 test: scratch copy of `~/emu/win31/WINDOWS` with 8514.DRV, VDD8514.386, VGADIB.3GR
and the 8514 fonts expanded from `~/emu/win31/inst/win31/disk1-2` (msexpand), SYSTEM.INI
display.drv/fonts/386grabber/display changed; `win` on machine=svga_ati_mach8.

- [x] Windows 3.1 8514.DRV at 1024x768: desktop, windows, menus, text, icons, scroll bars draw
      correctly. Needed in the 8514 engine (Mach8 only, `xga_mem_base` set):
  - [x] read commands (PCDATA, WRITE clear) return pixels through PIX_TRANS, GP_STAT bit 8
        DATA READY (the driver reads back its off-screen memory test)
  - [x] WRT_MASK applied (font cache: eight 1-bit glyph images in the eight planes)
  - [x] RD_MASK bit n+1 selects plane n (bit 0: plane 7) for "source selects mix"
  - [x] across plane host data on a 16-bit bus: 4 pixels per byte in bits 4-1, groups aligned
        to X mod 4 (as in 86Box)
  - [x] PIX_CNTL mix select 2 with a CPU data mix source: the data are pixels (icons)
  - [x] the VGA blanking its screen does not blank the 8514/A picture
- [x] Mouse pointer: the driver uploads its 32x32 masks with CMD 41B1h (single pixel mode, one
      word per pixel, the bit for X mod 4 of the low byte counts) and saves the screen under it
      with blits that have the RW bit clear (C0B2h), which draw all the same
- [x] 8514.DRV has no 640x480 mode: it writes fixed 1024x768 timing and does not look at the monitor ID.
      "8514s" in SETUP.INF is the same driver with dpi=96 (small fonts) instead of dpi=120
- [x] 8514.DRV runs with 16 colors if 42E8h bit 7 is clear ("ati mach8 memory size=512"). Its host pixels
      for lines come with CMD 2319h (bit 12 clear): the high byte is the first pixel, with 256 colors it
      is 3319h (low byte first)
- [x] Windows programs: 22 programs (Windows accessories, Entertainment Pack games, SimFarm, Word 2, VB 3, Photoshop 4,
      WinDoom up to the WinG test, Wheel of Fortune...) started with RADICAL (640x480) and 8514.DRV (1024x768), the first
      against the Trio64V+: no drawing error found, no invalid I/O. Not errors: both drivers load brighter dark colors
      (8514.DRV: BFh, RealPalette in the DDK source, RADICAL: C0h). RADICAL draws Photoshop's disabled scroll arrows
      dark red, color 1 is already in the host data
- [x] Windows session with mouse and keyboard, RADICAL (640x480) against the Trio64V+, 8514.DRV (1024x768) looked at:
      moving windows, menus, Notepad, Write, File Manager, Paintbrush, a DOS box full screen and in a window, 320x200x256
      and 640x480x16 DOS programs with Alt+Tab, 8 rounds of opening and closing programs, leaving and restarting Windows.
      Found and fixed: doublescan=false left out every second line, and vga.mode = M_LIN8 of the Mach8 picture was also
      used for CPU access to the VGA memory behind it (VGA_CPUAccessMode()), so the VDD saved 320x200x256 screens wrongly
- [x] WinG and WinDoom: the WinG display test finishes (it takes about 4-5 minutes with RADICAL, 1.5-2 with 8514.DRV and
      the Trio64V+), then the demos, a short game and the 480x300, 640x400 and full screen views run with RADICAL and
      8514.DRV. Also on the Trio64V+, so not Mach8 errors: garbage in the line above the status bar, wrong desktop colors
      after Alt+Tab from full screen. The top and bottom bevel of the WinDoom view are swapped with RADICAL: this follows
      the WinG profile in WIN.INI, the Trio64V+ with the profile of RADICAL draws the same picture. The other way round
      (RADICAL with the profile of the Trio64V+, WinG does not choose it) WinDoom stops with "A severe system error",
      every time. It needs both the first 16 letters of the S3 profile (ECHG...) and 1 as the 65th character; ECHG...0
      and HG...1 run. WING.DLL (Ghidra): the 64 letters pick one of 9 blit methods A-I per case, the 65th character sets
      a flag, the 66th is the result of a test that writes into a compatible bitmap through GDI internals (H/F: it
      worked, U: not). RADICAL gets U, which turns off methods E and F, and WinG then only picks G and H. The bitmap
      pixel format test before it passes with all three drivers (WGF.EXE: 00 F9 FA FC FF). RADICAL reports
      RC_DEVBITS (RASTERCAPS CF99h, 8514.DRV 07D9h, Trio64V+ 6F99h): its compatible bitmaps can be device bitmaps in
      the offscreen memory, which WinG cannot write to. So most likely a driver property, not an emulation error
      (not shown on real hardware)
- [x] The VGA Wonder modes after the change of the mode selection (eb1de93bd): 29 BIOS modes on 5 ATI machines, memory
      contents and picture the same as before
- [ ] Windows for hours, other games in use
- [x] ATI Graphics Ultra BIOS at POST: loads shadow sets 1 and 2, then a FIFO test (32EEh bit 4: 16
      writes stay in the FIFO, 9AEEh = FFFFh, 3AEEh tag, 1AEEh data), LINEDRAW and CUR_X/CUR_Y, memory
      patterns 55h and AAh folded with OR and AND blits, RAM addressing (SCAN_TO_X without DP_CONFIG,
      blits with mix 13h D+S). All pass with 1024KB and 512KB. It needed: top/left scissors with 11 bits
      signed, mixes 10h-1Fh (plane mask rules of the guide), the 8514/A data path for SCAN_TO_X when
      CMD or FRGD_MIX was written after DP_CONFIG (rule from 86Box, measured on a real card there),
      CRT readback B2EEh-D2EEh
- [x] ATI Graphics Ultra BIOS: INT 10h does not call the Mach8 functions (direct calls only from the far
      entries 0064h/0068h and POST), but reads 56EEh/56EFh for the timing of modes 54h and 55h
- [x] EEPROM through the Mach8: 7AEEh bits 12-15, 62EEh bit 14 (as the 8514/Ultra ROM uses it on a 16-bit
      bus), the same EEPROM as through 1CEh (an inference). The Graphics Ultra BIOS sends the word number
      straight and has its own layout, see vga_ati.cpp. Word 8 = 01h, 04h, 08h, 10h, 20h selects its 800x600
      timings, word 9 = 02h, 04h, 08h other 1024x768 ones (01h: the same as 0, interlaced)
- [x] EEPROM bits of 7AEEh in 8-bit mode (bits 0-2 and 7). The 8514/Ultra ROM (11301113140_ROM.BIN 1B65h) reads
      12EEh bit 1 (BUS_16) and on an 8-bit bus drives the EEPROM through 7AEEh bit 0 data, 1 clock, 2 chip select,
      7 select (84h/85h, 80h) instead of bits 12-15 (C000h/D000h, 8000h). New option "ati mach8 bus width" (16, 8):
      12EEh bit 1, and the layout 7AEEh decodes. Test: M8EE8 (scratch) reads the same 64 words with each layout on
      its bus, a word written with the 8-bit layout reads back with the 16-bit one; the other layout reads FFFFh.
      The Graphics Ultra BIOS only lets a FIFO tag mismatch pass with BUS_16 clear. GDI tests: no pixel differences with 8.
- [x] FIFO test (LOCAL_CNTL bit 4) keeps 8514/A registers as well. What is left in the FIFO runs when the test ends (an
      inference, as in 86Box), an engine reset empties it. The data read (1AEEh) takes an entry out, in 86Box the tag
      read (3AEEh) does, the BIOS reads tag, then data and works with both
- [x] 86Box notes (measured there): CMD and LINEDRAW_OPT share the line bits (A2EEh bits 2, 3, 5-7), the one
      written last counts; A2EEh reads back only 06EEh. Done, except for a NOP: RADICAL writes LINEDRAW_OPT 070Ch and
      then CMD 0000h before each line, with the 86Box rule its lines got the end pixel GDI leaves out (124 pixels in
      the GDI test, all where 8514.DRV has none). So CMD opcode 0 leaves LINEDRAW_OPT alone, an inference
- [x] 8514/A interrupts (SUBSYS_CNTL bits 8-11, SUBSYS_STAT bits 0-3) on IRQ 9: vertical blank, pixel
      inside the scissors, engine idle. Tested with a small DOS program only. IRQ 9 is an assumption
      (IRQ 2 of the ISA bus)
- [x] Interrupts with host data, both engines: engine idle after the last PIX_TRANS write or read, inside
      scissors with the first pixel there (reads count too)
- [x] 8514/A host pixels with mix select 0 (dropped before, the pixel size came from the VGA mode)
- [x] Invalid I/O (SUBSYS_STAT bit 2 and interrupt): reading PIX_TRANS without DATA READY, or more than 16
      writes in the FIFO test. Cleared by the ack bit or an engine reset
- [x] Invalid I/O locks the FIFO (guide page 8-15): engine register writes are ignored and PIX_TRANS reads give all
      ones (a guess) until the ack bit or an engine reset. A real FIFO overrun can not happen here, only in the
      FIFO test. RADICAL, 8514.DRV (GDI test) and the Graphics Ultra BIOS POST never cause it
- [x] 8514/A short strokes (9EE8h, degrees), they were not drawn at all. Engine idle and inside scissors
      interrupts. CUR_X/CUR_Y after a vector line (CMD bit 3). Tested with a DOS program against the ATI
      strokes (C6EEh)
- [x] 8514/A short strokes in octant mode (CMD bit 3 clear)
- [x] 8514/A lines have one step function for draws, host data, reads, polygon lines and strokes: diagonal step
      at error term 0 or more (the S3 code had > 0, host data lines compared with MAJ_AXIS_PCNT), CUR_X/CUR_Y
      and ERR_TERM at the end of the line. 8514.DRV writes the error terms of the guide, that fits only 0 or
      more. Its slanted lines differ in a few pixels from before, and from the VGA Wonder driver (drawn by
      software)
- [x] 8514/A short strokes with host data and as reads. The guide says that the first vector of a pair does not
      take host data correctly, it is drawn without them here
- [x] 8514/A color host reads give FFh outside of the scissors (guide page 8-22)
- [ ] The same for reads with the ATI engine? The guide describes it for the 8514/A scissors only, 86Box does
      not do it there

- [x] 8514/A pattern registers (BEE8h functions 8 and 9, mix select 1), aligned to X mod 8 of the
      screen: hatched brushes
- [x] CMD opcode 4 (vertical nibble fill): the background of opaque text in 8514.DRV. Opcode 3
      (vertical fill) shares the code, no program seen that uses it. Neither takes host data
- [x] MEM_CNTL (BEE8h function 5): linear addressing only, others are logged
- [x] Destination color compare (PIX_CNTL bits 3-5) in the 8514/A engine, from the Mach32 guide, NOT
      tested: no program seen that uses it

## Stage 3

ATI's RADICAL driver for Windows 3.1 (MACHW3.DRV, 1994, `~/emu/win311/inst/ati/mach8`) runs at
640x480, 800x600 and 1024x768. Checked with a GDI test (pens, hatches, pattern brushes, ROPs, DIBs,
overlapping blits, text, clipping) against the VGA Wonder 256-color driver.

- [x] Detection: 96E8h read back at 96EEh, ROM address in 52EEh, far calls C000:0064h/0068h
- [x] VGA DAC ports (3C6h-3C9h) ignored while the Mach8 is displayed
- [x] Own BIOS is 32KB like the Graphics Ultra BIOS (MACHW3V.386 clears B8000h-C7FFFh)
- [x] Own BIOS: the 800x600 shadow set is the one the Graphics Ultra BIOS loads with EEPROM word 8 = 04h
      (36MHz). Sets 1 and 2 are loaded at POST like the ATI BIOS
- [x] Polygon boundary lines (CMD opcode 5, A2EEh bit 1) and polygon fill types A and B (PIX_CNTL bits
      1-2) and C (DP_CONFIG bit 1), from the Mach32 guide. Tested with a DOS program only: the example
      in the guide, a concave polygon with both engines. Which pixel of a row a boundary line draws is
      an inference (the last one, see XGA_Mach8PolyLine()). ATI's MACH.DRV 2.4 uses type A for its CRYSTAL
      fonts, with RD_MASK as is (not rotated as for "source selects mix"), see MACH32-TODO.md
- [x] Monochrome reads: 8514/A nibble mode (CMD bit 1; bit 0 of each byte set as in 86Box), DP_CONFIG bit 2.
      Tested with a DOS program only, the expected values are from the guide. PIX_CNTL bit 2 without nibble
      mode (a byte per pixel) is an interpretation, not tested
- [x] Bresenham line reads, polygon boundary line reads (FFh for the skipped pixels), blits that read (opcode
      6, nibble mode: each byte is the AND of the pixels in a group of 4, as in 86Box). Tested with a DOS
      program only
- [x] CMD opcode 5 with host data (the skipped pixels take data as well). Monochrome host data for lines: bits
      4-1 by X mod 4, with CMD bit 1 a byte for each group of 4 (it was the S3 format, 8 pixels per byte)
- [x] 8514/A host data: BKGD_COLOR and FRGD_COLOR writes are data during a transfer, other engine registers (8514/A
      and ATI) end it and the rest is drawn without host data (guide page 8-14). The guide does not tell what a host
      data source gives then, 0 is a guess. Reads and ATI engine transfers are not changed. An engine reset drops the
      rest. Host rectangles to the left and up end properly now. Tested with a DOS program only
- [x] ATI monochrome host data for blits to the left: the leftmost pixel is the most significant bit (guide
      page 9-42). 86Box selects the bit order with LSB_FIRST instead. Tested with a DOS program only
- [x] 16-bit ATI color reads with an odd width go on with the next row, the last word is padded with 0 (from
      86Box, "measured on a real card"). MACHW3.DRV does not depend on it: its multi-row reads are multiples
      of 4 pixels wide. Its single row reads with an odd width (file offset 74B5h) do not use the extra pixel
- [x] PIX_TRANS (words) as background color and E6E8h as foreground color while there is no transfer, also data
      after the last pixel of one

- [x] ATI extended engine (xxEEh): linedraw (FEEEh, 9AEEh, A2EEh), DEST_X_START/END (A6EEh,
      AAEEh, AEEEh), SRC_X_START (B2EEh), background/foreground function B6EEh/BAEEh, pattern
      data (82EEh/8EEEh), bounds accumulators, Bresenham count — as used by the ATI Windows
      Mach8 drivers
- [x] Shadow CRTC sets (46EEh/5AEEh)
- [x] 512KB ("ati mach8 memory size=512"): 1024x1024 with 4 planes after 4AE8h or MEM_CNTL, 512KB with a
      byte for each pixel after GE_PITCH (76EEh). An inference that fits the Graphics Ultra BIOS's POST,
      8514.DRV (16 colors) and RADICAL (640x480 with 256 colors). RADICAL refuses 1024x768 with 256 colors
      (not enough memory)
- [x] 512KB: the two 4-plane banks of 640x480 with 256 colors (Y_CONTROL = 0, MEM_CNTL PLANE_SELECT). Engine Y is
      2Y+(Y&1) (Mach32 register guide, MEM_CNTL), display line Y shows row 2Y+(Y&1). Bank 1 is kept as the high
      nibble of the same byte, PLANE_SELECT picks the nibble for engine reads and writes. The display order follows
      the Y_CONTROL the program wrote, as the POST locks Y control in shadow set 1 (46EEh = 3Fh, the 1MB Graphics
      Ultra table; a 512KB board's is not known). Test M8SK1 (scratch): two banks, a blit in one, reads in both,
      all 640x480 pixels right
- [x] 8514/Ultra (Mach8 only, with another VGA in passthrough): `ati 8514 ultra = true` with machine=vgaonly,
      svga_et3000, svga_et4000 or svga_paradise. The same Mach8 with its own memory and its own DAC: vga.dac holds the
      DAC the monitor shows, the other one waits in vga_mach8.cpp and is swapped in for port access (02EAh-02EDh for the
      8514/Ultra, 3C6h-3C9h for the VGA, both can be read and written while the other picture is shown). While the
      8514/Ultra is shown, VGA_DetermineMode sets M_LIN8 and keeps the VGA's mode for CPU access to the VGA memory. The
      EEPROM is on the Mach8 (7AEEh, 62EEh), "ati eeprom file" keeps it.
      - EEPROM (vga_ati.cpp ATI_8514Ultra_EEPROMInit): what INSTALL 4.00 saves with its factory defaults (Shift-F7, F10),
        read back from "ati eeprom file". INSTALL (unpacked from EXEPACK, 041D:0244) reads words 0-1Eh and 31h-33h: words
        0 and 1 are four entries of an enable bit and a 7-bit ROM location in 2KB steps (bits 15/14-8, 7/6-0), and with
        none enabled the card is "new, or unconfigured" (041D:0CC7: the welcome screen, no diagnostics). INSTALL saves
        the ROM's location n in word 1 as 8000h | (n+1) << 8 | 80h | n, which is what ATI's ROM writes to 52EEh; word 1
        follows the ROM here. Word 2: monitor 9 ("70Hz Non-interlaced 1024x768") in bits 8-13, bits 14-15, 3, 0-2. Words
        3-1Fh: that monitor's CRT timings, 20h-2Dh its name.
      - ROM (int10_memory.cpp): 4KB with 55AAh, 01h "761295520" "40" at 30h as ATI's ROM, Load Shadow Set and Set Mode at
        64h/68h (the Graphics Ultra code), in the VGA BIOS space so that it is not a UMB: C600h with DOSBox-X's VGA BIOS
        (32KB then, as for the Graphics Ultra), after a VGA BIOS image otherwise. The POST loads both shadow sets. 52EEh =
        80h + the ROM's 2KB block: ATI's RADICAL driver looks for " 761295520" in the ROM and, as ATI's ROM has 01h there,
        wants bit 7, or it stops with "MACHW3-21: The ATI Mach8 (8514 Ultra) ROM BIOS cannot be accessed". ATI's ROM writes
        the next block with bit 15 to the high byte while it pages code in (46E8h), so 52EEh is the ROM address on the
        8514/Ultra (inference). ATI's TEST.COM checks the ROM with a CRC-16 (polynomial 8005h, initial 0, each word from
        bit 15) that must end at 0 over the first 2KB (words 0-3FFh) and over the window at 800h (words 400h-7FEh, for
        each page selected with 46E8h): check words at 7FEh and FFCh, then the byte sum at FFFh.
      - CONFIG_STATUS_1: EEPROM_ENA and ROM_LOCATION (bits 9-15), CONFIG_STATUS_2 without SHARE_CLOCK.
      - Tested: U8T (scratch: detection, 52EEh and ROM, both DACs written and read with either picture shown, 640x480
        drawing, back to VGA text) on all four VGAs, pictures identical. Windows 3.1 8514.DRV (1024x768) and RADICAL
        (MACHW3.DRV, 640x480): desktops pixel-identical to machine=svga_ati_mach8, a full-screen DOS prompt and back as
        well (the DOS text differs only in a few glyphs of the two BIOS fonts). ATI's 8514-ULTRA INSTALL 4.00
        (`~/emu/dostest/box/ati-mach8-ultra`, which refuses the Graphics Ultra): main menu, system information (16-bit
        (E)ISA, 1MB VRAM, "ROM found at C6000h", "EEPROM is enabled", the power-up configuration from the EEPROM),
        Set Power-Up Configuration (ROM address C600:0000) and F10 (takes some 10 s: write, read back and compare per
        word; the saved EEPROM is the same as the defaults), Run Diagnostics (TEST.COM, see below). Save state: saved with U8T's picture shown, then
        both DACs and the picture overwritten, loaded: picture pixel-identical, both DACs read back as saved
        (hostkey=ctrlalt, saveremark=false; the Ctrl+Alt+S also reaches the program, so it must not end on that key,
        or the shell has gone on when the state is loaded).
- [ ] 8514/Ultra: left to do
      - ROM relocation: INSTALL lets the user choose the ROM address (2KB steps) and saves it in EEPROM word 1; the ROM
        stays at its place here. Choosing another address, its check ("There seems to be problem with this ROM
        location", its map shows "adapter RAM" from C800h on even with umb=false) and moving the ROM where the EEPROM
        puts it after a reboot are not done.
      - ATI's TEST.COM ("Extended Test Sequence 1.46V1", INSTALL's Run Diagnostics; also on machine=svga_ati_mach8, which
        skips the ROM test as it has a VGA). Passes now: ROM Integrity (8514/Ultra), Register Integrity, FIFO, RAMDAC,
        Video RAM, Test Sequence 2. Still failing on both cards:
        - "Test Sequence 1 / 14216 27DB 0016 RAM Post Examination Failure": a signature test. It plays a table of 1230
          port writes (COM address 29A4h: lines, blits, patterns, short strokes, LINEDRAW, scissors, host data, the
          extended engine; scratch tools/seq1dump.py lists them), folds the screen with seven halving blits (76D2h) and
          compares one 8x8 read-back (8514/A rectangle read 43F0h at 0,0: 32 words, the first pixel in the high byte)
          with the data at 2964h. The fold mix is 13h (S+D), so each of the 64 bytes is the sum mod 256 of all pixels
          of one (X mod 8, Y mod 8) class of the 1024x1024 area: a wrong pixel shows in its class with its value.
          Scratch T1.COM shows the drawing before the fold (palette 3-3-2, value = R | G<<3 | B<<6, tools/pix.py
          reads it), tools/fold.py sums a screenshot and prints the difference to the signature (checked against the
          emulator's own fold, T4.COM). 53 of the 64 classes match now (none before). Done for this sequence:
          - From 86Box's notes: foreground sources 4, 6 and 7 (Mach8_ExtraSrc), the 92EEh source compare, the
            DEST_CMP_FN bit 6 nibble test (entries 377/379), PATT_INDEX cleared by the engine reset, color reads FFh
            outside the scissors, and in a blit (DEST_Y_END) the foreground source of FRGD_MIX when FRGD_MIX or CMD
            was written after DP_CONFIG (entries 352-385: the largest step, 4 to 24 classes).
          - ERR_TERM, DESTX_DIASTP and DESTY_AXSTP have 13 bits on the ATI chips, bit 12 the sign (guide pages 8-39,
            8-52, 8-53); entries 39-117 write 1FFEh for -2 (0 to 4 classes). The same for the BRES_COUNT terms.
          - Short strokes with host data (entries 624-627, from 86Box): the first drawing vector of a word takes its
            colour from the word's low byte; a stroke left waiting for its data is completed by the next register
            write, with that write's low byte (24 to 28 classes).
          - The Mach8 does not move SRC_X/SRC_Y on (the Mach32 reads back the current source position, R_SRC_X), from
            86Box (28 to 33 classes).
          - LAST_PEL_OFF drops the last pixel of each row of a host data rectangle too (guide page 8-32; entries
            485-554 send 6 bytes for 3x3 rectangles), 33 to 38 classes.
          - An 8514/A blit with host data (CMD C3F5h, entries 559-561) fills the destination rectangle from PIX_TRANS;
            the later blits copy that square (38 to 45 classes).
          - FILL_RECT_VNIB with host data (entries 531-554: 3x3 rectangles, 6 bytes each) takes data for the first two
            columns of each nibble, the third and fourth repeat them: an inference from the signature, which has the
            first column again in the third (45 to 51 classes). Its column order (down each column) fits too.
          - SCAN_TO_X takes the FRGD_MIX foreground source too when FRGD_MIX was written after DP_CONFIG, also with
            DRAW set in DP_CONFIG (entry 607: DP_CONFIG 6211h, FRGD_MIX 27h; 86Box only does this with DRAW clear),
            51 to 53 classes.
          Left: classes (6,0)+5 (7,0)+5 (7,1)+6 (6,2)+6 (6,5)-18h (0,6)+3 (2,6)+2 (6,6)+4 (0,7)+3 (1,7)+2 (7,7)+4
          (x mod 8, y mod 8, expected minus ours). Small values in pairs of neighbouring classes. Ruled out with
          scratch tools/blitsim.py: other source/destination conventions for the extended blits of entries 762-898
          (every variant breaks many classes). The nibble mode copies of entries 1144-1229 only give steps of 11h.
          Checked by hand and right as far as the guide goes: the degree lines of entries 0-38, the 32 mix functions
          of entries 118-272 (each 8514/A blit moves DESTY one row down, rows 101h-120h hold the 32 results).
          tools/stairsim.py tries other rules for the nibble mode blits at the end: a plain copy fits best.
        - Test Sequence 2 (71 pairs of a port-write table and a check (port, value, mask), listed at COM address 5A31h,
          after the setup tables 1860h, 086Fh, 0852h, 0878h; then the table 5A10h, the fold and the data at 50ACh)
          passes. The scratch program PAIRS.EXE plays all pairs from TEST.COM and logs every failed check, run after
          TEST.COM; tools/pairdump.py decodes a pair; T6.COM (the stub in place of the fold at 5BBDh, with the 8514/A
          display switched on) shows the drawing for tools/fold.py. From 86Box (vid_ati_mach8.c, measured on a real
          Graphics Ultra, its notes name these TEST.COM checks):
          - BOUNDS grow with every LINEDRAW point (start, end, index 5), a coordinate outside the device space
            -512..1535 counting as 2047 or -2048.
          - LINEDRAW pre-clip (Mach8 only, Mach8_ClipPoint): CLIP_MODE (LINEDRAW_OPT bits 9-10) rejects lines beyond one
            scissor edge (a move: CUR goes to the end), a line with an end outside the device space is a clip exception
            (not drawn, CUR stays, the following line ends are counted in CLIP_OVERRUN until a start point).
            EXT_GE_STATUS: bits 0-3 CLIP_OVERRUN, 8 CLIP_INSIDE, 9-12 CLIP_FLAGS (outcodes of the last point: 8 above,
            4 below, 2 left, 1 right), 15 POINTS_OUTSIDE.
          - A line advances the pattern by its length: not after its end point.
          - A DP_CONFIG write sets the 8514/A foreground source (FRGD_MIX bits 5-6) from its own, source 0-3.
          - With the 8514/A pitch the engine wraps X modulo 1024 and the address at the end of the memory (pairs 16h
            and 17h draw at (555h,2AAh) and (2AAh,555h), the signature has them at (155h,2AAh) and (2AAh,155h)).
          An inference for pair 0Fh: a DP_CONFIG write without its polygon bit also clears the 8514/A polygon fill
          (PIX_CNTL bit 2), else its host data rectangle (CMD 43F1h, PIX_CNTL still A004h from pair 02h) is not drawn.
        - Test Sequence 1's last part (entries 1144-1229) copies a host data rectangle with 8514/A blits in nibble
          mode (C0F3h) to destinations X 90h-93h: a plain copy (the guide: nibble mode without host data only makes it
          faster), which also fits the signature best of the rules tried.
        - The text in the test patterns is garbled.
      - "Passthrough is not connected" (8-INFO 2.70): it loads VGA DAC colors with 4AE8h = 6 and compares DISP_STAT bit 0
        (SENSE) after the VGA retrace, reading 1 while R, G and B are all 20 or less (of 63). The index it loads is 6 at
        first and then the last SENSE bit, so on the real card the comparator cannot simply see the screen background.
        SENSE stays 1 here.
      - "IRQ jumper is not set" (8-INFO): the vertical blank, engine idle and invalid I/O interrupts reach IRQ 9 (test
        IRQT, scratch); 8-INFO's wait before it looks runs only when two flags it sets elsewhere are set, not followed.
      - ATI's ROM image (11301113140_ROM.BIN: 2KB window plus a 2KB page at 800h selected with 46E8h) is not used.
      - With an ATI VGA Wonder (the usual partner) the EEPROM and DAC code would have to tell the two cards apart.
- [x] Save state test: operations half done (extended engine host data and read, 8514/A read), the
      pattern registers and ERR_TERM survive a load in a new process. Windows 3.1 with RADICAL and
      8514.DRV: save and load in the same session. Loading a Windows session in a new process
      works since the device handles are reopened (dos_files.cpp)
