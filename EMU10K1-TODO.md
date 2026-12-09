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
3. **Voice engine** (done apart from the cache and interpolation ROMs, see below): 64 voices
   reading 8/16 bit mono/stereo samples from host memory through the page table (PTB, 4 KB
   pages, MAPA/MAPB), pitch (CPF/PTRX/IP), interpolation, volume (CVCF/VTFT, the envelope engine
   ENVVOL/ATKHLDV/DCYSUSV/...), the filter, loops and loop / half loop interrupts (CLIE/CLIP,
   HLIE/HLIP, SOLE), the FX send amounts and routing to the DSP's FX buses. Wave playback in
   Windows (CTMM16.DRV) needs this and stage 2.
4. **Recording** (done, see below): ADC (ADCBA/ADCBS/ADCCR), mic and FX capture buffers with
   the half/full interrupts; the [sblive] recording source.
5. **Wavetable** (works, see below): MIDI on the voice engine with SoundFonts (CTWT16.DRV, SFMAN).
6. **Save states.**
7. **Game port function** (PCI function 1, 1102h:7002h, CTMISC.INF): the PCI bus emulation
   does not decode function numbers yet (every function reads as function 0), so the card is a
   single-function device for now.
8. **DOS legacy**: Creative's DOS drivers (SBEMUL/SB16 emulation) use the I/O capture of the
   Sound Blaster, MPU, AdLib, PIC and DMA ports (INTE virtual SB/MPU bits, HCFG legacy capture
   fields) with an interrupt; see the AudioPCI legacy capture for the DOSBox-X side
   (`io_snoop_handler`, NMI).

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
    that way, reading IPR until it is 0). The MIDI transmit/receive bits are latched (set at
    reset and on events), else the driver loops in its interrupt handler.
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
    in guest memory as 16 bit samples. ALIGN and CLEAR not emulated.
  - Checked: with Creative's microcode the front output is the FX bus 0/1 input inverted,
    delayed 3 samples, times 1.6 at the driver's default wave volume (TD1C = 65ABFh), plus a
    faint default reverb (residual about -26 dB). Whether real cards have the same gain is not
    known; the AC'97 PCM out gain above 0 dB (the driver sets +4.5 dB) counts as 0 dB so it
    does not clip the 16 bit output.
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
    Linux emux driver, scaled by 44100/48000.
  - Modulation envelope (ENVVAL/ATKHLDM/DCYSUSM), 0-1, to pitch (PEFE bits 15-8, 32 IP units per
    step) and filter cutoff (PEFE bits 7-0, 56.25 cents per step).
  - LFO 1 (TREMFRQ: tremolo 12 dB at the extremes, rate 0.039 Hz steps; FMMOD: vibrato, filter)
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

## Open questions

- The cache: CCCA starts 30 frames past the buffer start (the cache fill, like Linux's ccis),
  here playback starts at CCCA, skipping those frames. CCR/CLP/the cache registers are not
  emulated.
- LOG/EXP exact format; SKIP test bits; internal tank size and compression; ALIGN/CLEAR.
- Send amount scaling (/255 here), the output gain (see stage 2).
- Exact envelope shapes (attack curve, decay in dB vs linear for the modulation envelope), LFO rate
  of TREMFRQ, the hardware's filter design and its scale (fitted, see stage 3), send amount
  scaling ("exponential-ish" per Linux, linear here), the interpolation ROMs.
