# ATI Mach8 (machine=svga_ati_mach8) — plan and status

The machine is an ATI Graphics Ultra: a 28800-4 VGA (`vga_ati.cpp`, 512KB) plus the Mach8
(ATI 38800-1) 8514/A compatible accelerator with 1MB of its own memory (`vga_mach8.cpp`). The
monitor shows the VGA or the Mach8 ("passthrough"). The 8514/A drawing engine is the S3 8514
compatible engine in `vga_xga.cpp`, pointed at the Mach8 memory.

References: WHATVGA `8514A.TXT` (8514/A registers), "ATI Technologies Super VGA Chipsets"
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

## Stage 2 — next

- [ ] Windows 3.1 with the IBM 8514 driver (8514.DRV), 640x480 and 1024x768: check drawing,
      text, BitBlt with host data (PIX_TRANS E2E8h), pattern fills, cursor
- [ ] ATI Graphics Ultra BIOS: what it does with the Mach8 at POST, INT 10h extensions for the
      Mach8 (if any), the EEPROM on the Mach8 side (7AEEh in 8-bit mode, ROM/EEPROM control)
- [ ] 8514/A interrupts (SUBSYS_CNTL bits 8-11, vertical blank IRQ)

## Stage 3

- [ ] ATI extended engine (xxEEh): linedraw (FEEEh, 9AEEh, A2EEh), DEST_X_START/END (A6EEh,
      AAEEh, AEEEh), SRC_X_START (B2EEh), background/foreground function B6EEh/BAEEh, pattern
      data (82EEh/8EEEh), bounds accumulators, Bresenham count — as used by the ATI Windows
      Mach8 drivers
- [ ] Shadow CRTC sets (46EEh/5AEEh)
- [ ] 4 bits per pixel modes (512KB 8514 boards, MEM_CNTL), 8514/Ultra (Mach8 only, with another
      VGA in passthrough)
- [ ] Save state test
