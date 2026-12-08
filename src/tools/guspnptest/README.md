# Gravis UltraSound PnP (AMD InterWave) hardware tests

DOS command-line versions of the hardware tests in the GUS PnP `SETUP.EXE` (1997,
Borland C++ / Zinc, InterWave SDK). Each program repeats SETUP's port accesses for one
test, recreated from a disassembly of SETUP.EXE, without the graphical interface. They
run on a real card or under DOSBox-X with `gustype=interwave` and `isapnpbios=true`.

Exit code 0 means the test passed, 1 failed, 2 usage error or card not found.

| Program | SETUP test (image offset) | What it does |
|---|---|---|
| `IWIRQ irq` | UltraSound IRQ, SB IRQ, CD IRQ, MPU IRQ (1C88C) | Puts the IRQ in PnP LDN0 70h (72h and the other devices' IRQs off), reads back UICI/UDCI through 2XB to pick the IRQ to hook (as SETUP's 58F5:06F2 does), then runs the codec timer (I21:I20 = 61A8h, 250 ms) with IEN. Passes on 4 timer interrupts within 2 s. |
| `IWDMA ch` | Play DMA and Record DMA (1CC27, the same routine) | Sets the channel as both PnP DMA channels, and the GUS IRQ as both IRQ channels. Plays 16 bytes of 8 kHz mono u-law in codec mode 2 by single-cycle DMA (8237 mode 48h). Passes on the playback interrupt (I24 bit 4). |
| `IWPORT GUS base` | UltraSound base port (1C1A0) | Moves the card to 2X0 = 0 and checks that base + 0, 6, 8-0Fh, 100h-105h, 107h, 10Ch-10Fh read FFh, then moves the card to the base. |
| `IWPORT MPU base` | MPU port (1C6C0) | Same as above for the MPU-401 device (LDN4), offsets 0 and 1. |
| `IWMEM [quick]` | GUS memory test (1D4EE) | Enhanced mode (SGMI bit 0), LMCFI 53h[1:0] = 0, counts the 4 MB banks with LMCI 52h = xxxCh, sizes each in 16 KB steps, then writes and reads back AAh at every byte. `quick` checks every 4096th byte only. |
| `IWMPU [gus] [mpu]` | (not a SETUP test) MPU-401 emulation hardware | Plays both sides of the InterWave MPU-401 emulation: maps the general purpose registers at the MPU base (UGPA1I/UGPA2I, ICMPTI, URCR[6]), answers the application's writes in an NMI handler through the 2XB back door as a TSR would, and as the application sends reset and UART mode (expects the FEh ACKs) and a note on/off. Also checks the IVERI[1] MIDI port swap. Needs a configured card (IWINIT or the PnP BIOS); defaults 240h and 332h. |
| `IWROMDMP [full] [p3xr]` | (not a SETUP test) ROM dump | For real cards: dumps each ROM bank to `IWROM0.BIN`..`IWROM3.BIN`. Enhanced mode (SGMI[0]), LMCI (53h) bit 1 selects ROM for I/O memory cycles, address in 43h/44h, bytes read at LMBDR (P3XR+7) with auto-increment. Each bank is a 4 MB window (address bits 23-22) dumped to the size in LMCFI (52h) bits 7-5, or the whole 4 MB with `full`. Banks that read one repeated byte are skipped; a mirrored upper half is reported. Registers are restored. The card must be configured (IWINIT); `p3xr` skips the PnP search. Under DOSBox-X the reads come from DRAM (no ROM is emulated). |
| `IWSYNTH` | (not a SETUP test) enhanced mode synthesizer | SGMI[0] on, then plays three looping square waves on voice 0, half a second each, recording each to a WAV through the DOSBox-X integration device (port 28h): 8-bit from ROM (SMSI[7]), 8-bit from DRAM with SUAI = 1 and address bits 21-20 (local memory 500000h), 16-bit from DRAM at 180000h (local memory 300000h, table 8-6 doubling), then offset mode (SMSI[5], right channel off), the tremolo LFO and the vibrato LFO (SGMI[1], parameter block at 0F0000h), and effects processing (voice 1 feeds effects accumulator 0 through SEASI/EVOL, effects voice 8 (SMSI[0]) delays it 1000 frames through a 16-bit delay line in DRAM). It checks LMSBAI (51h, the 16-bit local memory port) against LMBDR byte reads, sets SAVI to 32 voices first (the frame rate must stay 44.1kHz) and checks the 10-bit frequency fraction by how far a voice at SFCI 0001h moves. `run.sh` runs it in a second session (gusmemsize=8192, a generated ROM image) and checks the frequencies, the channel levels, the LFO swings and the effects delay. On a real card it just plays the waves. |

`IWLIB.H` has the PnP (key, card search by vendor ID GRV0001, configuration read and write),
GF1 and codec helpers and SETUP's card open sequence. `IWHOOK.H` has the UICI/UDCI readback,
the interrupt hook and the GF1 part of the SDK's interrupt handler.

* `build.sh` builds the EXEs with Open Watcom (`WATCOM` defaults to `~/src/open-watcom-v2/rel`).
* `run.sh [dosbox-x]` runs the set headless in DOSBox-X and prints the results (IWSYNTH's check needs python3).
* `mkiwrom.py FFF DAT OUT` builds a 4 MB stand-in ROM image (`gus rom file=`) from an InterWave
  FFF/DAT patch set, e.g. `PATCHES\GSFULL4M.FFF` and `.DAT` from the GUS PnP install: a 512-byte
  header starting `INTRWAVE`, the FFF chunks from 200h, then the wave data. Mega-Em 3.11 checks the
  header, reads the FFF chunks through LMSBAI and plays the waves straight from the ROM. It plays a
  16-bit ROM wave from voice address 2 * start, counted in samples, and ends a one-shot wave at
  2 * (start + size - 1), so the image stores 16-bit waves 4-byte aligned with start = byte address / 4
  and size = samples / 2. Mega-Em needs VCPI: under DOSBox-X set `ems=emm386` and
  `emm386 startup active=true` in [dos].

SETUP's CD and ATAPI port tests are not included; the GUS PnP card has no CD interface.
