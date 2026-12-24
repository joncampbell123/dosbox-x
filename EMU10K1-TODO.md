# Sound Blaster Live! (EMU10K1): plan and status

Emulation of the Creative Sound Blaster Live! (EMU10K1) PCI sound card, `[sblive] type=sblive`,
in `src/hardware/emu10k1.cpp`.

## References

- There is no public data sheet. The register reference is the Linux ALSA driver:
  `include/sound/emu10k1.h` and `sound/pci/emu10k1/` (`emu10k1_main.c` init, `io.c` register
  access and wall clock waits, `voice.c`/`emupcm.c` voice setup, `emufx.c` DSP microcode,
  `emumpu401.c`, `irq.c`, `memory.c` page table), in ~/src/linux-6.18.36.
- Possible further sources: the older OSS driver Creative contributed to Linux 2.4
  (`drivers/sound/emu10k1/`, more comments on the voice engine and the FX8010), the `as10k1`
  assembler in alsa-tools (DSP instruction set), and the kX project driver.
- The driver to test with: the SB Live! CD, ~/emu/win98/sblive.iso, already installed in
  ~/emu/win98 (2026-12-09). Windows 98: `AUDIO/ENGLISH/WIN9XDRV/CTSB10K1.INF` matches
  `PCI\VEN_1102&DEV_0002&SUBSYS_80611102` (CT4760); `EMU10K1.VXD` (mmdevldr), `CTMM16.DRV`,
  `CTWT16.DRV`, `CTSYN.VXD`, `SFMAN.VXD`, `CIFMAN.VXD`. DOS drivers (SB16 emulation) in DOSDRV.
- The card's behaviour as seen by the driver (logging its register accesses in DOSBox-X) is
  the final check where the Linux driver says nothing.

## Stages

1. **PCI device and registers** (done, see below). Windows finds the card and loads the
   driver.
2. **FX8010 DSP** (first version done, see below): run the microcode (512 instructions, 16
   opcodes, GPRs, hardware constants, tank (delay line) memory, the condition codes and skip,
   DBG register halt/single step) once per 48 kHz sample, from the FX buses and inputs to the
   outputs; the AC'97 front outputs go to a 48 kHz mixer channel with the AC'97 master/PCM
   volumes.
3. **Voice engine** (done apart from the cache contents and interpolation ROMs, see below): 64
   voices reading 8/16 bit mono/stereo samples from host memory through the page table (PTB, 4 KB
   pages, MAPA/MAPB), pitch (CPF/PTRX/IP), interpolation, volume (CVCF/VTFT, the envelope engine
   ENVVOL/ATKHLDV/DCYSUSV/...), the filter, loops and loop / half loop interrupts (CLIE/CLIP,
   HLIE/HLIP, SOLE), the FX send amounts and routing to the DSP's FX buses. Wave playback in
   Windows (CTMM16.DRV) needs this and stage 2.
4. **Recording** (done, see below): ADC (ADCBA/ADCBS/ADCCR), mic and FX capture buffers with
   the half/full interrupts; the [sblive] recording source.
5. **Wavetable** (works, see below): MIDI on the voice engine with SoundFonts (CTWT16.DRV, SFMAN).
6. **Save states** (done, see below).
7. **Game port function** (PCI function 1, 1102h:7002h, CTMISC.INF): the PCI bus emulation
   does not decode function numbers yet (every function reads as function 0), so the card is a
   single-function device for now.
8. **DOS legacy** (first version, see below): Creative's DOS SB16 emulation (SBEINIT.COM,
   SBECORE.BIN) through the I/O capture of the Sound Blaster, MPU, AdLib, PIC and DMA ports.

## Done

- **Stage 1.** PCI 1102h:0002h revision 07h, subsystem 1102h:8061h, class 040100h, 32 bytes of
  I/O (BAR0), INTA#, PCI power management capability.
  - I/O: PTR/DATA (all pointer registers kept: 64 channels x 40h per-channel registers,
    40h-7Fh global, GPRs 100h-1FFh, tank data 200h-2FFh, tank address 300h-3FFh, microcode
    400h-7FFh), IPR (write 1 to clear), INTE, WC (48 kHz sample counter and the channel being
    serviced, from emulated time), HCFG, the MPU-401 UART (MIDI out, ACK on reset and UART
    mode), TIMER (the interval timer interrupt), AC'97 (SigmaTel STAC9721 IDs).
  - CLIP/HLIP write 1 to clear; IPR channel loop bit from CLIP & CLIE and HLIP & HLIE.
  - IPR channel loop: the channel number is the highest pending channel; writing IPR with the
    channel loop bit set clears that channel's CLIP/HLIP bits (Creative's driver acknowledges
    that way, reading IPR until it is 0). The MIDI transmit/receive bits are latched on the
    event, else the driver loops in its interrupt handler, and only while their interrupt is
    enabled in INTE; the receive bit goes when the last byte is read (2026-12-22, from the
    drivers, not measured). XP's emu10k1m.sys (handler at 10C30h) reads IPR and with one of the
    two bits set takes the interrupt as not its own, also with the timer bit (200h) it waits for.
    It leaves the MIDI port to the port class driver, which reads the data and never writes IPR.
    With the bits always set XP was silent, and with level triggered interrupts it hung. Test:
    `src/tools/sblive/slmidi.asm`.
  - The card sits in fixed PCI slot 12: in the first free slot it took the S3's place and
    Windows detected the video card again and asked for the Windows 98 CD. (`[audiopci]`
    registers with -1,-1 and may do the same.)
- **Stage 2 (first version).** All 16 opcodes (LOG/EXP approximate), SKIP with the three
  condition terms, the condition codes, the constants 40h-55h, ACCU/CCR/noise/IRQ/DBAC, the DBG
  single step halt and ZC (tank counter held at 0, read back by the driver). Microcode writes
  update the decoded program (the driver patches it while it runs, from the interval timer).
  - Tank data registers hold 20 bits (host bits 19-0, DSP bits 31-12, as the Linux driver's
    FFFFF000h mask on external tank data shows). Creative's microcode keeps its volumes in
    tank data registers that are not used for tank memory, so this matters for the level.
  - Tank memory: internal 8K samples (size assumed) kept uncompressed, external at TCB/TCBS
    in guest memory as 16 bit samples. ALIGN and CLEAR not emulated. (Replaced after SLPROBE 6:
    16 bit floats, ALIGN and CLEAR, see below.)
  - Checked: with Creative's microcode the front output is the FX bus 0/1 input inverted,
    delayed 3 samples, times 1.6 at the driver's default wave volume (TD1C = 65ABFh), plus a
    faint default reverb (residual about -26 dB). Whether real cards have the same gain is not
    known. (Before the FX bus scale of stage 8 the AC'97 PCM out gain above 0 dB counted as 0 dB
    so that it would not clip; it is applied now, the driver sets +4.5 dB.)
- **Stage 3 (first version).** Voices read through the page table (PTE = (address << 1) |
  index without HCFG expanded memory), 8/16 bit, mono/stereo pairs (the odd channel follows the
  even one), linear interpolation (the next sample past the loop end comes from the loop start,
  else 8 bit playback clicked once per ring), loops with loop and half loop interrupts, SOLE stop at the
  loop end, the four sends through FXRT with the send amounts in PTRX/PSST/DSL.
  - With the envelope engine on (DCYSUSV bit 7) the pitch comes from IP (exponential, E000h =
    unity: Creative's driver writes a rough PTRX and an exact IP) and the volume is full less
    IFATN (0.375 dB steps), silence in release. Creative's driver plays wave audio with
    sustain level 0, so the envelope itself (attack/hold/decay/sustain) cannot be taken
    literally yet.
  - Creative's driver uses a silent voice with a loop half the length of the playback ring as
    its interrupt source and reads the playing voice's CCCA to see which half to refill.
  - Checked in Windows 98 (waveOut on the "SB Live! Wave Out" device): TADA.WAV (22 kHz
    stereo) bit-exact on the FX bus except the interpolation, and tones at 8000/11025 Hz 8 bit
    and 22050/44100/48000/96000 Hz 16 bit, mono and stereo, at the right pitch and channels.

- **Stage 3, modulation engine.** With the envelope engine on (DCYSUSV bit 7), every 32 samples
  (666 us) a voice's envelopes and LFOs advance and set its pitch, volume and filter targets
  (written to PTRX/VTFT/CVCF; Creative's driver reads CVCF's volume to pick voices to steal):
  - Volume envelope: delay (ENVVOL 8000h-n ticks; above 8000h, as Creative's driver and Linux
    write BFFFh, the envelope starts at the peak), attack (linear, ATKHLDV bits 6-0), hold
    (ATKHLDV bits 14-8), decay to the sustain level (DCYSUSV bits 14-8, 0.75 dB steps) and
    release (writing DCYSUSV with bit 15), 96 dB per decay time. Writing DCYSUSV with bit 7 set and
    bit 15 clear after it was off or released starts a note. Times: the EMU8000 tables of the
    Linux emux driver, scaled by 44100/48000. (Replaced after SLPROBE 6 by the card's counting
    engine, see below.)
  - Modulation envelope (ENVVAL/ATKHLDM/DCYSUSM), 0-1, to pitch (PEFE bits 15-8, 32 IP units per
    step) and filter cutoff (PEFE bits 7-0, 56.25 cents per step).
  - LFO 1 (TREMFRQ: tremolo 12 dB at the extremes, rate 0.039 Hz steps, 0.0457 Hz
    after SLPROBE 6; FMMOD: vibrato, filter)
    and LFO 2 (FM2FRQ2: vibrato, rate), triangles, delays LFOVAL1/2.
  - Pitch from IP (exponential). Creative's driver writes PTRX as Linux's IP_TO_CP(IP), which is
    piecewise linear and up to a semitone off, so the hardware must use IP.
  - Filter: two pole resonant lowpass, Q from CCCA bits 31-28 (1.5 dB steps), cutoff byte 28.125
    cents per step from 127 Hz (00h) to 8 kHz (FFh, open). This scale is fitted: Creative's
    driver programs cutoff/PEFE pairs for 2GMGSMT.SF2 (piano 00h/5Ch, flute 50h/5Fh, organ C9h/12h,
    snare and hi-hat ABh/3Ch) whose filter frequencies then match the SoundFont's (PEFE units match
    exactly: 1012 cents -> 12h, 450 -> 08h, 3375 -> 3Ch).
- **Stage 5.** "A: SB Live! MIDI Synth" plays in Windows 98 (midiOut test: programs 0, 19, 40, 56,
  73 and drums). Against FluidSynth with the same SoundFont: right pitches, envelopes and levels
  close, spectral centroid within 10-15% except the violin (the driver leaves out the preset's
  filter offset, it seems).
- **Stage 4.** The AC'97 codec input (the [sblive] "recording source": silence, hiss, a 1 kHz
  tone, or the Windows microphone) goes to DSP inputs 10h/11h after the codec's record gain (1Ch).
  Creative's microcode copies it to the ADC capture outputs 2Ah/2Bh (and mixes it into the
  outputs for monitoring). The ADC buffer (ADCBA, size code ADCBS, index ADCIDX) records 2Ah/2Bh
  at the ADCCR rate (bits 2-0: 48, 44.1, 32, 24, 22.05, 16, 11.025, 8 kHz), left and/or right
  (bits 3, 4), 16 bit, through a lowpass and linear interpolation from 48 kHz; the mic buffer
  (MICBA/MICBS/MICIDX) records output 2Ch at 8 kHz; the FX buffer (FXBA/FXBS/FXIDX) records the
  outputs FXWC selects, 16 bit at 48 kHz. Half full and full set IPR bits (INTE gates them).
  Writing a size code restarts the buffer. Creative's Wave In records through the ADC buffer at
  all rates (it writes ADCCR 1Ch for 22.05 kHz stereo, 0Fh for 8 kHz mono, 19h for 44.1 kHz
  stereo, 0Eh for 11.025 kHz mono); with the 1 kHz tone the recordings are clean (THD+N 0.06% at
  16 bit stereo), at the right rate and about -11 dBFS. When the driver starts, its microcode
  passes the input to the outputs at full level for about 100 ms before the mixer settings are
  in: with the tone as the source, a short loud burst. Mic and FX capture are not tested.
- **Stage 6.** The card's state is a record ("SBLIVE", length, data) appended to the mixer
  component after the GUS RAM record: the PCI configuration space (the PCI bus emulation does not
  save it), the registers, the voice and capture state, the DSP's GPRs, tank memory and microcode,
  the AC'97 registers and the MIDI UART. The decoded microcode, the I/O handlers and the interval
  timer event (the PIC's restore calls EMU10K1_RestoreEvents()) are rebuilt from them. The data is
  the raw structs of the build, with a version number; a record of another length is not loaded,
  a state without the record leaves the card as it is. Tested in Windows 98 through the debugger's
  SAVESTATE/LOADSTATE (mcp_server): saved during waveOut streaming with MIDI notes playing, loaded
  1.5 s later, the stream goes on from the saved point (same phase), the buffers keep finishing
  every 250 ms and the program ends normally. Without the notes, a 20 s stream like it has no
  discontinuity at all (sample accurate phase tracking of both channels).
- **Stage 8.** Legacy capture: with INTE bits 27-21 (master/slave DMA, master/slave PIC,
  virtual SB at INTE bits 31-30: 220h/240h/260h/280h, AdLib 388h-38Bh, MPU at bits 29-28:
  300h/310h/320h/330h) an access to one of those ports (DOSBox-X's io_snoop_handler, as for the
  AudioPCI) latches HCFG bits 31-29 (function: 0 MPU, 2 SB, 3 AdLib, 4 master PIC, 5 master DMA,
  6 slave PIC, 7 slave DMA), 28-24 (address bits 4-0), 23 (write), 22 (word) and 21 (event; write
  1 to clear, the fields with it; they are read only), and asserts SERR# when the PCI command
  register enables SERR#. SERR# goes through port 61h as on PCI chipsets (keyboard.cpp,
  KEYBOARD_PCI_SERR): it latches bit 7 and raises the NMI unless bit 2 disables it; writing bit
  2 = 1 clears the latch, a pulse while it is set is lost. One event at a time: accesses while
  one is latched in HCFG are lost.
  The access itself goes on (to nothing at the SB ports when [sblaster] is off; the DMA
  controllers and PICs are only watched). Creative's SBECORE handles the NMI under EMM386 and
  emulates the instruction.
  - Creative's driver: SBEINIT.COM runs SBECFG.EXE, which reads %CTSYN%\CTSYN.INI section
    [CTSYN.DRV] (SBPort, SBIrq, SBDMALo, SBDMAHi, MPUPort, OplPort, PCIPort, PCIIRQ, SBEnable,
    JoyEnable, JoyPort, WaveSet = the 22 kHz FM waveset, \WINDOWS\SYSTEM\DEFAULT.ECW). The
    Windows driver writes that file normally ("SB Emulation in DOS follows the Windows
    settings"); the test image had none (SBEINIT: "Config file is incomplete. SBPort"), a
    hand-written one works. SBEINIT enables INTE 3CE80700h (SB 220h, AdLib, MPU 330h, both DMA
    controllers, bit 19 "Mr. Hand"; not the PICs) and loads its own DSP program: FX bus x4 plus
    the inputs straight to the outputs.
  - Tested in Windows 98's DOS mode (BootGUI=0, [sblaster] sbtype=none, [midi] mpu401=none)
    with src/tools/audiopci/sbtest.c: DSP reset (AAh) and version 4.13, AdLib timer detection,
    single cycle 8 bit DMA with its IRQ 5 after 1.98 s, auto-init (16 IRQs in 3 s and one after
    the exit), MPU-401 reset/UART mode acknowledged: PASSED; the 440 Hz playback clean (0.49%
    THD+N, 43% of full scale for a 78% sine). No event lost.
  - FX bus scale: the voices put their output on the FX buses at 1/4 of full scale. Before,
    full scale, the DOS microcode's x4 clipped the SB test tone (31% of the samples). Linux's
    microcode multiplies the PCM buses by 8 and plays at half volume (VTFT 8000h), unity with
    1/4. Windows wave out is now about -10 dBFS for a half scale sine (driver defaults, +4.5 dB
    PCM gain at the codec).
  - FM, MIDI and 16 bit DMA tested with a second program (FM sine on OPL channel 0, a General
    MIDI flute through the MPU in UART mode, 16 bit mono DMA on channel 5 with command B0h): all
    play, FM a clean continuous 440 Hz, the 16 bit tone 0.59% THD+N with its IRQ after 0.99 s.
    How the driver does FM: SBECORE synthesizes the OPL at 24858 Hz (pitch 2125h) into a 512
    frame stereo ring (voices 8/9); a silent voice 63 with a 256 frame loop at the same pitch
    gives the loop interrupt (CLIE bit 63) every half ring, the handler reads voice 8's CCCA and
    fills the other half (about 1.2 ms of guest time per half at 200000 cycles).
  - Windows 98's boot logo: IO.SYS keeps a timer hook (0070:02E8 in that image) that every other
    tick waits for the vertical retrace (3DAh) and reprograms the palette with IRQ0 still in
    service, holding the card's IRQ off for up to 10 ms; the FM ring then plays a stale half
    (a phase jump twice a second). Logo=0 in MSDOS.SYS for these tests. Guest behaviour, not
    the emulation's.
  - Not tested yet: DOS games, and the DOS boxes of Windows (the VxD's capture: Windows only set
    INTE bits 31-30 so far).
  - The card is brought up to the current emulated time on every register access, and loop
    interrupts come at their exact sample (since 2026-12-14, see the render model below).
  - DOSBox-X has one io_snoop_handler: with the AudioPCI's legacy capture also on, the card
    that set it last has it (a log message says so).
  - **The sample cache.** CCCA is the cache fetch address; playback trails it by the samples in the
    cache. Writing CCR sets that lead from CCR_CACHEINVALIDSIZE (bits 31-25), and writing CCR or
    CCCA puts the play address at CCCA minus the lead. Creative's drivers write CCCA = start + 3Ch
    with CIS 3Ch, Linux start + 61 with CIS 61, and both start playing at the start. The loop and
    half loop interrupts come when the fetch address passes the point (Linux: "triggered shortly
    after CCR_READADDRESS has crossed the boundary ... ahead of the actual playback position").
    With stop on loop end the fetch stops at the loop end and the voice stops when the play
    address gets there. Before this, playback started at CCCA and skipped the first 3Ch samples
    of every SB block.
  - **doslib's hw/sndsb TEST.EXE under SBECORE** (2026-12-09, Windows 98 DOS mode, BEATCOMP.WAV
    22050 Hz 8 bit, the dos86l build). Two problems, both in Creative's SBECORE 4.05, not the
    emulation (traced instruction by instruction; the card returns what SBECORE's own state asks
    for). A small test program that reprograms single cycle DMA for every block passes
    everything: 14h (16 IRQs in 3 s), 90h and 91h (22 IRQs in 2 s), D0h, DSP reset stops, DMA
    count readback.
    - Single cycle (1.xx method, TEST's default auto-init DMA with 14h blocks): when a block
      crosses the end of the DMA buffer, the next IRQ comes 1.7 s late (a whole 8FF0h buffer) and
      the guest's IRQ handler is then quiet for about 24 s. SBECORE (addresses in its flat 32 bit
      segment 0160h, base 19C000h): the 14h handler (3B074) makes its stream format with flag
      2000h, a stream with one voice; without it a stream gets a second voice with its loop end
      at the period, as a period timer (2C7CA-2C8A0), and everything that needs a period checks
      the flag (stream +85h bit 20h) and skips. 3B810-3B8A0: with auto-init DMA, when fewer bytes
      are left to the end of the DMA buffer than the DSP length (here 62h of 5BEh), 3B8DE starts
      a stream over the whole buffer from its start with a period of 62h. A one voice stream
      cannot interrupt at that period: the voice loops the whole buffer (loop interrupt on, stop
      on loop end off) and nothing interrupts until its loop end. The 62h byte tail is skipped as
      well. INTE has no interval timer on.
    - High speed (2.01 method, 48h + 90h at 22050 Hz): plays cleanly, but stopping it hangs for
      6-8 s. SBECORE's status read for 22Ch (3A27B) answers FFh (busy) while its DSP state (+17h)
      is 1 or 2, set by the high speed commands; only its DSP reset (3A3BB) leaves it. It
      imitates the SB 2.x/Pro rule (high speed takes no commands, only reset) while reporting DSP
      4.13. TEST takes DSP 4.xx as not blocking (sndsb.c sndsb_update_capabilities:
      hispeed_blocking = 0), so its stop writes D0h instead of resetting and polls the busy
      status (about 500000 trapped reads, interrupts off) until its write gives up, then resets.
      Those runs were at cycles=30000.
    - Rechecked at cycles=150000 (2026-12-09, after the SLPROBE changes; TEST switched to the 2.01
      method in its Parameters dialog with keys sent through the debugger, timed with the BIOS tick
      count): high speed still plays cleanly (no clicks or clipping, spectrum as the 4.xx part), and
      stopping takes about 4 s longer than on the emulated SB16 (playback runs 15.25 s for a 10.44 s
      gap between the keys, the SB16 11.15 s). The busy wait scales with the CPU speed; it stays as
      long as SBECORE answers busy and TEST does not reset.
    - Levels: 2.01 seemed 10 dB louder than 4.xx, but that is BEATCOMP.WAV (a quiet intro of 15 s,
      about 12 LSB RMS, then about 45 LSB): the 4.xx run played the intro. Logged in both modes:
      TEST writes only the master volume (30h/31h, C0h) at startup, SBECORE's GPRs are set once, and
      the stream voice (62 in 4.xx, 61 in 2.01) is set up the same (IFATN 0Eh plus sustain 7Fh: CVCF
      804Dh, -6 dB; sends B and C FFh to buses 1 and 0; 8 bit, no filter, ROM 0, the DMA buffer as
      the loop). At the same passage the SB Live! is 5.4 dB below the emulated SB16: SBECORE's -6 dB.
    - Halt commands (2026-12-10, a small 16 bit test, SBHALT, at cycles=400000; each mode plays,
      then halt, continue and exit auto-init, logging IRQs, DMA count movement and busy reads; the
      emulated SB16, DSP 4.05, as reference). SBECORE implements them outside high speed: 8 bit 1Ch
      and C6h with D0h/D4h/DAh, 16 bit B6h with D5h/D6h/D9h; halt freezes the count and stops IRQs,
      continue resumes both, exit auto-init ends after the current block with one IRQ. Same as the
      SB16. High speed 90h: 22Ch reads busy on every read (17636 of 17636), D0h cannot be written
      for 2 s, and written anyway it is ignored (the count moves, 11 more IRQs in 500 ms); only DSP
      reset stops it. High speed 91h leaves high speed when its block ends. The SB16 takes D0h in
      high speed within 4 us. So TEST's /stopres (stop by DSP reset) is the right way under SBECORE.
    - Detecting the emulation (2026-12-10, SBEINIT.COM 4.05 disassembled, plus a probe under
      emulation that lists the MCB chain and vectors before and after SBEINIT). The DSP version
      (4.13) does not tell it from a real SB16. SBEINIT stays resident (INT 21h 3100h): an MCB named
      SBEINIT, 4720 bytes (MEM /C: SBEINIT 4,736), its environment freed. SBECORE is in XMS and not
      in the MCB chain. SBEINIT's INT 2Fh handler (09B9): AX=DEE1h install check returns DEE2h (DEE1h
      unchanged without it); DEE2h is the 1606h (Windows exit) path, which a second SBEINIT run calls
      after the check ("... currently loaded ..."); DEE3h is the 1605h (Windows start) path; 530Bh
      with BX=2 shuts down and BX=3 restarts (a power management notice, not confirmed). It also
      hooks INT 15h 4F53h (Ctrl+Alt+Del shuts the card down), INT 21h 4Bh, INT 20h and INT 27h
      (counts program starts and exits, skips COMMAND, checks for \WIN paths), INT 6Eh and the
      Live!'s PCI IRQ vector (IRQ 11 here, so INT 73h; the SB IRQ 5 vector is unchanged). Its calls
      into SBECORE are INT 67h AX=DEE1h with a function in BH (00h, 01h, 06h, 08h, 0Ah, 0Dh-10h,
      12h, 14h-1Bh) and AX=DEE0h, in the unused part of the VCPI range; the real mode INT 67h vector
      stays in EMM386 and SBEINIT reads the IDT (SIDT), so SBECORE most likely takes them in
      protected mode. Known from the disassembly only, not called. For TEST: INT 2Fh DEE1h -> DEE2h
      means Creative's SB16 emulation, which needs hispeed_blocking = 1. Not checked on the card.
    - Single cycle 14h with half the DMA buffer per block (2026-12-10, a small 16 bit test, SBSC, at
      cycles=400000; 8 bit, time constant 211 (22222 Hz), 14h issued again from the IRQ handler, each
      block refilled after it plays with a continuous 110 Hz sine so the capture shows skipped or
      repeated samples as phase jumps; the emulated SB16 as reference). Every case plays each block
      once and in order with one IRQ per block, and the DMA count is at the block end at each IRQ:
      A, auto-init DMA over 2N with N = 1024; B, single cycle DMA over 2N reprogrammed at the wrap;
      C, single cycle DMA reprogrammed for each half; D, as A with N = 1500; E, as A with 14h 3 ms
      after the IRQ. Exact halves never take SBECORE's auto-init tail path above (fewer bytes left
      to the buffer end than the block), so there is no long stall. But every block ends about 48
      samples (about 2.1 ms) early and the next starts at once, a phase jump of +45 to +55 samples
      per block in the capture: IRQs every 44.0 ms in A instead of about 46.1 ms. B and C also have
      gaps of about 1 ms, D has uneven IRQ intervals (10-120 ms, average 65 ms against 67.5 ms), E
      has the 3 ms gaps plus the skip. The SB16 plays A-D without skips (D clean; A-C have a 3-5 ms
      gap about every 330 ms, not investigated). Likely cause, not proven (a trace of SBECORE's
      voice writes failed): its 14h stream is one voice that stops when its fetch address reaches
      the block end, about 60 samples (CIS 3Ch) ahead of the play address, so the cached samples
      are never heard (stop on loop end, as SLPROBE 5 measured).
    - On the real machine (the user, 2026-12-10): TEST's 1.xx playback under SBEINIT behaves as in
      DOSBox-X. The 1.7 s stall came from TEST using auto-init DMA with single cycle 14h; with
      single cycle DMA it plays normally. Single cycle playback on the card also stutters slightly,
      depending on the DSP block size (less noticeable with an 11 kHz file), which fits a fixed loss
      per block.
    - SBSC on the card (2026-12-14, the Pentium III, plain DOS with EMM386 NOEMS and SBEINIT 4.00):
      the card cuts the blocks short too, by a constant 1.82 ms (about 40 samples at 22222 Hz,
      time constant 211) per block, against about 46 samples here. A 44.26 ms (44.23-44.28; 1024
      samples are 46.08 ms), B 44.36 ms (44.26-44.45), C 44.44 ms, D 65.68 ms (65.65-65.71: steady,
      the same 1.82 ms short of 67.5 ms), E 46.52 ms. As here every block plays once and in order,
      one IRQ per block, the DMA count at the block end at each IRQ. Differences: here 6 samples more
      are cut, B and C have gaps of about 1 ms, and D's IRQ intervals are uneven (10-120 ms) where
      the card's are steady. (SBSC's first version hung the machine: its writes to the DOSBox-X
      integration device at 28h/29h hit the master PIC's alias on the real chipset; the markers are
      now only written with /IG.)
    - Fixed (2026-12-14): the stream is voice 63, not the FM ring as assumed above. SBECORE moves
      its loop window (PSST/DSL) to each block and sets stop on loop end, and voice 63's loop
      interrupt drives the SB IRQ. The extra cut, B/C's gaps and D's spread came from the 1 ms render
      blocks (writes acting from the block start, loop interrupts at the next callback) and from a
      bug in SBSC: its IRQ handler read the BIOS tick count without allowing for a PIT wrap with
      IRQ 0 still pending, so some timestamps were one tick (54.9 ms) early (D's 10.8 and 120.6 ms
      are 65.7 -/+ 54.9; the "max 4294956xxx" values in A and C are the same). With SBSC fixed and
      exact timing, at 400000 cycles: A 44.34 ms (44.33-44.38), B 44.45 ms (44.31-44.61), C 44.55 ms,
      D 65.77 ms (65.75-65.80), E 46.58 ms; about 1-2 samples less cut than the card. On the card
      SBSC's D results were steady anyway.
  - **DOOM2 and Hexen at cycles=150000** (2026-12-09, SBEINIT, the guests' reads of 22Eh timed, WAV
    capture from the guest; Hexen needs one key at its demo notice, and Esc during its startup
    screen quits it). The SB IRQ acknowledges average 11.63 ms (DMX's 11.61 ms blocks; 13.45 ms at
    30000 cycles), spread 1.9-2.0 ms against the SB16's 0.8-1.0 ms (SBECORE synthesizes FM before
    passing the IRQ on; DMX's buffer is 186 ms). DOOM2 clean. A tick per FM ring turn (20.5 ms) in
    quiet parts came from the 8 point interpolation reading memory before the loop start; it now
    reads the loop's end there. Hexen: two waveform jumps in 85 s (to 6700, mid-swing, then smooth);
    none on the SB16. Explained below.
  - **The Hexen jumps** (2026-12-09, voices recorded separately, events logged in emulated time):
    all in the SB stream (voice 10, 8 bit stereo, DMX's 4096 byte buffer as a 2048 frame loop of
    128 frame blocks), none in the FM ring (voices 8/9). Each is 2-28 frames into a block or on its
    last frame: DMX rewriting the block playback has just entered. Before each, an SB period
    interrupt (voice 62) came due during SBECORE's FM ring handler (voice 63), which takes about
    3 ms at 150000 cycles, so DMX saw its IRQ about 3 ms late (13.9-14.9 ms intervals). Hexen title
    loop, 97 s: 150000 cycles 3 jumps; with the card brought up to the current time on every port
    access (mixer FillUp) 12 and 16; 400000 cycles 0 (FillUp: 2). Rendering only from the mixer
    callback (1 ms blocks; guest writes act from the block's start) gives DMX slack it lacks with
    exact timing, so the render model stayed then (exact since 2026-12-14 for SBSC). On a real machine SBECORE's handler is much shorter:
    this is emulated CPU speed. DOS games under SBECORE want more than 150000 cycles.

- **Measured on an SB Live! (SLPROBE 3, 2026-12-09, a CT4620-class card, revision 08h, subsystem
  80271102h, in plain DOS; the probe is src/tools/sblive/slprobe.c, a DOS/4GW program).** What changed in the
  emulation:
  - DSP: MACS1/MACW1 subtract the exact product (A << 31 - X*Y, then rounded down), not the rounded
    product. The accumulator keeps the whole product: as operand A of a MAC it adds at full precision,
    read otherwise it is its integer part saturated; MACINT leaves X*Y in it at the same scale; the non-MAC
    instructions leave A + X*Y (one case: rounded toward zero). LOG/EXP: the exponent field has as many
    bits as X needs (at least one), exponent = X - shift, IEEE style exponent 0 without the leading one,
    X = 0 is A >> 1 (EXP: << 1), Y 0/1/2/3 = sign of the input / positive / negative / inverted, all
    about 200 vectors exact. Register 57h reads as 0 except as SKIP's A; SKIP with another A tests no
    flags and writes 0 to R; R gets the flags. Borrow (02h) is set after almost everything (cleared
    after one MACS1 that went negative). The noise registers have their low 10 bits clear.
  - SKIP's test word: single terms as the emulation had them; mode 1 is AND; but no skip for 3FFFFFFFh
    and FFFFFFFFh with all three terms true (modes 0 and 3 not as guessed): SLPROBE 4 maps the modes.
  - Voices: the FX bus scale 1/4 confirmed; send amounts are n/256, the volume n/65536, linear. CVCF is
    the current volume and filter and moves 1/64 of the way to the target (VTFT, or the envelope) every
    sample. A voice at pitch 0 or stopped still plays its current sample. CLIPL is set only with CLIEL
    on; HLIPL was never set, even with HLIEL on.
  - Filter: an exact fit (under 1 LSB) to a two pole lowpass without zeros in state variable form
    (b = F^2, a1 = 2 - F^2 - F D, a2 = F D - 1), F doubling every 42.7 units (28.125 cents), D growing
    2^0.484 per 64 units; Q divides D by 2^(q/4) and the input by about 2^(q/8) (Q 8 measured -6 dB,
    Q F -11 dB), also with the filter open (FFh).
  - Interpolation: 8 points, close to a Blackman windowed sinc (half sample taps -0.0012, 0.0194,
    -0.1133, 0.5951); at 1:1 the samples pass unchanged. ROM 7 at pitch 2000h was silent (not emulated).
  - Envelope: the sustain level is (128 - s) * 0.75 dB (7Fh = -0.75 dB); delay ticks of 32 samples,
    decay rate, IFATN 0.375 dB steps, the tremolo rate all as emulated. Not matched: the attack starts
    exponentially before going linear, and attack 7Fh takes about 8 ms (instant here).
  - Interval timer and wall clock as emulated (TIMER 0 = 1024).
  - Not yet understood: the cache. The fetch address CCCA advances one sample per sample and wraps at
    the loop end (CLIPL then); CCR's CIS and read address count through a 64 entry ring refilled in 16
    sample steps; CD0-CDF hold the sample data. Without a CCR write the cache keeps the previous voice's
    samples. SLPROBE 3's capture analysis assumed silence before the start; SLPROBE 4 prints raw
    windows at the start, the wraps and the stop.

- **SLPROBE 4 (2026-12-09, same card).** What changed in the emulation:
  - SKIP: bit 30 of the test word ANDs the three terms (else OR); within a term all its conditions
    must hold (low 5 bits flags set, high 5 bits flags clear), except in mode 1 where one is enough;
    an empty term is false. So 7FFFFFFFh is always, 3FFFFFFFh and FFFFFFFFh never. Measured for every
    mode with true/false/empty terms. Writing 57h does nothing. SKIP's A: only 57h gives the flags
    (constants, the accumulator, noise, DBAC, GPRs all test no flags set).
  - Flags: overflow (10h) also for the wrapping MACW/MACW1/MACINTW; borrow (02h) set unless the 32
    bit add of A and the product's integer part (negated for MACS1/MACW1; A + X for ACC3) carries.
    One TSTNEG case gave 07h (06h here).
  - Accumulator: TSTNEG/LIMIT/LIMIT1 leave A - Y, ANDXOR/LOG/EXP A + (X + 1) * Y (exact fit).
    EXP with an exponent above X: all 59 cases match the rule from SLPROBE 3.
  - Filter: Q gain 1 - q/16 up to Q 8, then 3/4 - q/32 (all 16 exact); D for Q 0 peaks at C0h (1.40)
    and falls to 1.0 at FEh (E0h 1.22, F8h 1.03), now a table; Q divides D by 2^(q/4) (Q 4, 8, C).
  - Interpolation ROMs 1-7: lower cutoffs (fitted 0.885, 0.69, 0.58, 0.47, 0.34, 0.25 of the input
    Nyquist for ROMs 2-7, 5-7 closely) and a DC gain of 0.944; ROM 1 rings past the window (taken as
    the whole band). ROM 7 is not silent (SLPROBE 3's silence was the filter state left over).
  - Envelope: attack 50h-78h within 10% of the table (43/22/11.5/9 ms); 7Fh about 6 ms (was instant);
    hold 7Eh 86 ms (84.5 here); decay 7Fh to silence about 20 ms. The attack starts slower than linear.
  - Cache: the cache holds 64 bytes. The play address trails CCCA by the CIS written but at most by the
    samples in the cache less 3: Linux's CIS 61 plays 16 bit mono from start + 32 (lead 29), Creative's
    3Ch plays 8 bit from the start. Capping stereo pairs as frames (13 for 16 bit) made Creative's DOS
    driver click in DOOM2, so the cap is per voice width only (stereo not measured). Stop on loop end
    stops the channel as CCCA passes the loop end, without playing the cached samples, and the channel
    then holds the sample at its address (16 bit: 2084 of a 64-2112 loop; 8 bit: 2052).

- **SLPROBE 5 (2026-12-09, same card).** What changed in the emulation:
  - Stereo pairs: the cache lead is per voice width as for mono voices (16 bit Linux setup: 29, from
    start + 32; 8 bit SBECORE setup: from the start); stop on loop end as mono. Matches the emulation.
  - Interpolation ROMs 1-7: the card's kernels taken from the steps at pitch 2000h at half sample steps
    (symmetric; DC gains 0.902, 0.944, 0.875, 0.912, 0.944, 0.944, 0.944), cubic between; they filter
    at 1:1 too. The steps now match within 1 LSB.
  - Flags: TSTNEG/LIMIT/LIMIT1 set normalized always and borrow when A < Y; LOG sets normalized but for
    a 0 result. One LIMIT case (A 4, X 111h, Y 5) lacks normalized on the card (not emulated).
  - HLIEL does not keep a bit written: the half loop registers (66h-69h) read 0 and there is no half
    loop interrupt.

- **SLPROBE 6 (2026-12-14, same card, three runs: 6, 6b, 6c; switches /TANK /NOISE /ENV /ENV2 /CAP).**
  The tank engine was read through the DSP (it copies the data registers to GPRs each sample;
  reading them from the host while the DSP is single-stepped gives garbage, the tank keeps running).
  What changed in the emulation:
  - Tank memory, internal: 8192 samples (a reader at 1FFFh gets the lap before). Register 0 works one
    sample behind the others: readers of a writer in register 0 get the sample written N + 1 samples
    before, readers of a writer in register 08h get N. ALIGN swaps the two timings (an ALIGN reader of
    a register 0 writer gets N; an ALIGN writer in register 0 gives plain readers N). Reads come before
    writes (a reader at the address being written gets the old sample). READ+CLEAR reads 0 and leaves
    the memory; WRITE+CLEAR writes 0; CLEAR or ALIGN without READ/WRITE does nothing to the memory.
  - Tank samples, internal and external: 16 bit floats over the 20 bit data. Sign bit 15, exponent
    bits 14-12, mantissa bits 11-0: exponent 0 holds magnitudes up to FFFh, exponent e
    (1-7) (1000h | m) << (e - 1); a negative x stores the magnitude of ~x with the mantissa bits
    inverted (FFFFFh -> 8FFFh, FEDCBh -> 9DCBh, F0000h -> C000h, 87654h -> F1D9h). So 13 significant
    bits; the dropped low bits of negatives read back set (F0000000h -> F0007FFFh in the DSP view).
    The external memory words were read from guest memory (EXT9A/B.BIN).
  - Tank data registers in the DSP view: a negative value reads with bits 11-0 set (C0000000h written,
    C0000FFFh read); positive values as written.
  - External tank: delay N with a writer in 80h; size 16 KB << TCBS. Very short delays (1, 16) on the
    card sometimes read the previous lap (the write going through a cache); not emulated.
  - Noise (58h/59h): bits 9-0 always clear; each read gives a new value. Not a visible shift register
    (consistent within windows, not globally); the emulation keeps its LCG, masked.
  - LIMIT/LIMIT1/TSTNEG flags over 216 vectors: as emulated, but normalized (01h) missing for X 111h,
    Y 5 with A 4, 6, 7FFFFFFFh (TSTNEG, LIMIT) and A 4 (LIMIT1). Not emulated.
  - Envelope engine: ENVVOL/ENVVAL count, one step per 32 samples:
    - delay below 8000h, +1 per tick up to 8000h;
    - attack 8000h up to C000h, + a for a < 10h, else (16 + (a & 15)) << ((a >> 4) - 1) (all 128
      values; 7Fh: 7C0h, 9 ticks; attack 0 never ends);
    - hold from 10000h - (127 - h) * 80h up to FFFFh, +1 per tick ((127 - h) * 128 ticks; 7Fh none);
    - decay from FFFFh down to the sustain level s << 9, - (d + 1) for d < 10h, else
      (17 + (d & 15)) << ((d >> 4) - 1) (all 128; 60h: 220h, 70h: 440h, 7Fh: 800h); release the same
      rate down to 0. A release in the attack turns the count into its level at the next tick
      (8200h -> 4000h, 8600h -> A000h, 8C00h -> D000h, 9800h -> E800h, A800h -> F400h, B800h -> FC00h),
      then counts down.
  - The level L is logarithmic: volume 2^((L - 10000h) / 1000h) (6 dB per 1000h, the sustain steps of
    200h 0.75 dB as measured before); the modulation envelope is L / 10000h. In the attack the level is
    10000h + g * 1000h, g piecewise linear in k = (count - 8000h) / 100h through (0, -16), (4, -8),
    (8, -4), (16, -2), (32, -1), (64, 0): the same for both envelopes, the volume and the release
    levels (so the "exponential start" of SLPROBE 3/4).
  - The engine writes VTFT: bits 31-16 the volume target, bits 15-0 the filter target (IFATN cutoff
    << 8 plus E * PEFE bits 7-0 * 512, 16 bits); and PTRX's pitch, 4000h * 2^(E * PEFE bits 15-8 / 128
    octaves) at IP E000h. Before the first tick the written VTFT is the target (the bump at the start
    of the round 1 attack captures).
  - The current pitch (CPF bits 31-16) moves to PTRX's target by ceil(difference / 64) every sample,
    also with the envelope engine off (4000h -> 8000h: 4100h, 41FCh, 42F5h, ...). It was set at once.
  - LFO frequency: 0.042 Hz per unit at 44.1 kHz as on the EMU8000, 0.0457 Hz at 48 kHz (tremolo at
    40h: 342 ms period; 0.039 gave 400 ms).
  - Capture: with INTE bits 7-5 on, the ADC/microphone/FX half and full bits come at the half and the
    end of the buffer at every ADCCR rate (as emulated, mask by INTE). Writing a 0 size (ADCBS etc.)
    stops the capture and keeps the index (it was reset); a new size starts at 0. The microphone
    buffer records output 2Ch at 8 kHz, word for word the ADC's left channel at 8 kHz.
  - ADC decimation filter (an impulse every 97 samples, ADCnn.BIN): symmetric FIR over about +/-32
    input samples, close to a Kaiser windowed sinc (beta about 3) with the cutoff at 0.47 of the
    output rate for 16 and 24 kHz (within 1% rms), 0.40 at 8 kHz (6% rms); 48 kHz passes the samples
    unchanged (gain 0.249 for FFFFh). Not emulated (the 4th order lowpass stays).
  - Under the emulation SLPROBE 6 now gives the card's results for the tank (but the external short
    delays), the attack curves (within 1 LSB), VTFT for each ENVVOL count, the rates, the release
    levels, the LFO tests (within 0.02) and the capture interrupts; the modulation envelope's pitch
    is within about 0.5 cents (the card's exp is approximate). Register reads led by up to 1 ms
    then (the 1 ms render blocks; exact since 2026-12-14).

## Open issues

Emulation:
- Game port (stage 7, PCI function 1, 1102h:7002h): the PCI bus emulation does not decode function
  numbers, so the card is a single-function device.
- The cache: the lead is the CIS last written and stays fixed; the hardware keeps refilling the
  cache (CIS and CCR_READADDRESS change), and the cache data registers (CD0-CDF) are not emulated.
  Without a CCR write the card keeps the previous voice's samples; here nothing is kept.
- Render model (exact timing since 2026-12-14, commit 26da61232): the card renders in the mixer
  callback and up to the current time before each register access, and a voice with its loop
  interrupt enabled gets a PIC event at the sample its fetch address passes the loop end (the
  pitch at scheduling time; the event looks again if it fired early). This matches SBSC on the
  card, but the 2026-12-09 Hexen test found more waveform jumps with it at cycles=150000 (12-16
  against 3; 400000: 2 against 0). Not rerun with this version; DOS games under SBECORE want about
  400000 cycles.
- FX8010: the LIMIT/TSTNEG/LIMIT1 cases (X 111h, Y 5) without normalized on the card; the noise
  generator's sequence (an LCG here, bits 9-0 clear as on the card); ALIGN on the external tank
  (not measured) and its short delay write latency.
- Envelope: the modulation envelope's pitch is about 0.5 cents off the card's (its exponential
  approximation); the phase bits of the envelope registers (DCYSUS bit 15 read back) not measured.
- Capture: the ADC's decimation filter (measured, SLPROBE 6, a windowed sinc; a 4th order lowpass
  here).
- The output gain: with Creative's microcode the front output is 1.6 times the FX bus at the
  default wave volume; the real card's analog level is not compared.
- Wavetable: the violin is darker than FluidSynth's (the driver seems to leave out the preset's
  filter offset); not compared on the card.
- Fixed PCI slot 12 (in the first free slot it took the S3's place). [audiopci] registers with
  -1,-1 and may have the same problem.
- DOSBox-X has one io_snoop_handler: with the AudioPCI's legacy capture also on, the card that set
  it last has it.

Tested in Windows 98, 2000 and XP (2026-12-22, a 441 Hz tone played and recorded, MIDI in opened,
long messages to each MIDI out):
- XP has a driver (wdma10k1.inf, emu10k1m.sys): installs and plays with and without ACPI on KVM,
  with ACPI also on dynamic_x86.
- Windows 2000's own INF does not list the subsystem 80611102h; Creative's WDM driver from the
  SB Live! CD (AUDIO/ENGLISH/WDMDRV) works with and without ACPI on KVM. It also played before
  the IPR change.
- Windows 98 (ACPI, dynamic_x86) with Creative's driver works, no interrupt loop.
- Windows Vista (2026-12-24, KVM) has no driver for the card. XP's installs (with an INF that names its
  own source files), but nothing plays until Creative's helper devldr32.exe runs: a red X on the
  speaker, waveOutOpen error 32. Not the emulation:
  - emu10k1m.sys opens a WAVEFORMATEXTENSIBLE stream as one mono voice per speaker, each with an
    effect object from sblfx.dll, and refuses it (14A00h, 30BE2h) when the DLL is not loaded. It loads
    the DLL into the kernel only on request 90012094h from user mode, which devldr32.exe brings about.
    Plain PCM streams open without it, but Vista's audio engine did not get a format that way.
  - XP has the helper running (ctwdm32.dll, an aux driver in Drivers32, starts it for the interactive
    user) and opens the same formats on the same emulated card. In Vista the files and the aux entry
    are there, but the helper was not running; why is not known.
  - Workaround in Vista, then log on again:
    reg add hkcu\software\microsoft\windows\currentversion\run /v devldr /d devldr32.exe
  - With it 5 of 5 plays of an 8 s sweep were clean with Vista idle. The right channel was 0.08-0.17 ms
    ahead of the left (the two voices start one after the other; the real card's gap is not known).
  - [ ] One earlier play slipped by about 0.8 ms once, around when Internet Explorer opened. Not seen
    again, cause not found.
  - [ ] Recording and MIDI in Vista are not tested.
- [x] About 30 ms of the 3 s off in most recordings: the test setup, not the card. SDL's disk audio
  takes a block of 1024 samples (21.33 ms) every SDL_DISKAUDIODELAY ms, with 21 it runs dry once
  every 2 s. With 22 there are no gaps.
- An older Windows 98 installation with the driver installed is fine on a quiet host (desktop within
  46 s after the restart, sound and MIDI work). The build from before the IPR change hangs there when
  a program opens MIDI in.
- [x] With the card, Windows 98 did not start properly on a busy host (DOSBox-X on a CPU shared
  with two busy loops, 2026-12-22): 0 of 30 starts had the desktop icons after 80 s, 9 of 62 failed
  for good ("BIOS error: POST function called while in protected/vm86 mode" or a fatal exception 0E).
  - Cause: the driver's DSP program (354 instructions, 65 tank registers) runs all the time, also in
    silence, and took about 190 ms of host time per second. With cycles=max the guest was left with a
    few hundred cycles per ms. Windows has the timer at 1000 Hz then, its handler took longer than
    1 ms, the interrupts nested and the kernel stack ran over (traced: 74h bytes per two ticks).
  - Fixed: the DSP program is prepared once (dsp_prepare), about 80 ms per second. The same output, bit
    for bit, as before with 120000 samples of random programs and one second of Windows' program.
    Under the same load 12 of 12 starts have the full desktop after 70 s.
  - [x] The floor of the automatic cycles was 200 per ms, low enough for this on a busier host or with
    another cause; now 2000 (CPU_CYCLES_AUTO_FLOOR, times the percentage of cycles=max). With twice
    the load 4 of 12 starts got to the task bar or icons in 100 s against 0 of 12; with the old DSP
    code and the first load no failure in 30 starts. DOS (Doom, Quake, Blood, Abuse, Crystal Dream,
    Blackthorne's setup; normal and dynamic_x86): the same on a quiet host and with 6-9 busy loops per
    CPU, where the cycles stay above the floor. With 14 loops and a forced hq3x scaler the floor is
    reached: 81-86% of real time instead of 87-93%, and the programs get further.
- Save states while the card plays (Windows 98, 2026-12-22, after the DSP change): a wave file with a
  tone rising every 0.5 s and a MIDI scale go on at the saved step after loading in the same and in
  a new process (KVM, dynamic_x86, normal), also with states saved by the build before the DSP change.
  - [x] Loaded in a new process, Windows 98 used a host CPU all the time (KVM: sound with gaps): the
    connection to the APM BIOS was not in the state, so the APM idle call failed. Now it is saved
    (SerializeAPM in bios.cpp). Host time per second after loading: KVM 850 to 230 ms, dynamic_x86
    860 to 195 ms.

Not tested:
- DOS games other than DOOM2 and Hexen under SBEINIT, and the DOS boxes of Windows (the VxD's
  legacy capture; Windows only set INTE bits 31-30 so far).
- SBEINIT's INT 67h AX=DEE1h interface into SBECORE (known from the disassembly only).

Not the emulation's (Creative's SBECORE or the guest, same on the real machine):
- High speed DMA reports busy and ignores D0h; only a DSP reset stops it (TEST.EXE: /stopres, or
  INT 2Fh DEE1h detection).
- Auto-init DMA with single cycle 14h blocks that do not divide the buffer stalls for a whole
  buffer at the tail (TEST.EXE: use single cycle DMA).
- SBECORE's -6 dB on the SB stream voice; DMX late refills at low cycle counts; the Windows 98
  boot logo's timer hook holding the card's IRQ off (Logo=0).

Side issue found while testing, in DOSBox-X's own SB16: SBSC cases A-C (single cycle 14h from the
IRQ) have a 3-5 ms gap about every 330 ms at cycles=400000; not investigated.
