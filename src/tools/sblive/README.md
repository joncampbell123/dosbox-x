# SLPROBE: SB Live! (EMU10K1) hardware probe

A 32-bit DOS program (DOS/4GW) that measures an SB Live! card for the DOSBox-X
emulation (`src/hardware/emu10k1.cpp`). Run it on the real card and under DOSBox-X
(`[sblive] type=sblive`, `ems=false`) and compare the two `SLPROBE.LOG` files. The
results of three runs on a card (revision 08h, subsystem 80271102h) are in
`EMU10K1-TODO.md` at the top of the tree.

## Building

Open Watcom:

    wcl386 -q -bt=dos -l=dos4g -ox -w4 slprobe.c

Copy `DOS4GW.EXE` (Open Watcom's `binw/dos4gw.exe`) next to `SLPROBE.EXE`.

## Running

Plain DOS: no EMM386 (sound memory and the capture buffer need physical = linear
addresses below 1 MB), no SBEINIT/SBECORE, no Windows. The program refuses to run
otherwise unless given `/FORCE`. It mutes the AC'97 master and PCM out, writes
`SLPROBE.LOG` in the current directory (flushed line by line, so a partial log
survives a hang) and puts back the DSP program, GPRs, HCFG, INTE, PTB/TCB/TCBS, the
PCI command register and the AC'97 volumes at the end. Reboot before using the card
with Creative's drivers again.

    SLPROBE [/DSP] [/TIMER] [/VOICE] [/CACHE] [/SERR] [/DSP2] [/VOICE2] [/DSP3] [/VOICE3] [/CACHE5] [/ALL]

With no switch it runs the last round (`/DSP3 /VOICE3 /CACHE5`); `/ALL` runs
everything (about a minute).

- `/DSP`: about 1000 vectors through every opcode (MACs and their rounding and
  saturation, the accumulator, ACC3, ANDXOR, TSTNEG, LIMIT, INTERP, LOG/EXP, SKIP),
  the constant and noise registers. `/DSP2`: SKIP's term combination for every mode,
  SKIP's A operand, writes to the CCR, the flags, EXP with large exponents, the
  accumulator after the non-MAC instructions. `/DSP3`: the flags after the compares,
  ANDXOR, INTERP and LOG.
- `/TIMER`: the interval timer and the 48 kHz wall clock against the BIOS tick.
- `/VOICE`: a DC sample on one voice read off the FX buses through GPRs: send amounts,
  volume, the CVCF ramp, filter DC gain and step responses, interpolation, envelopes,
  IFATN and the tremolo LFO. `/VOICE2`: Q 0-F, high cutoffs, interpolation ROMs, attack
  and hold. `/VOICE3`: interpolation ROMs with long capture windows.
- `/CACHE`: the sample cache with a ramp that encodes its own address, captured through
  the FX capture (output 30h) while CCCA, CCR, CPF, CLIPL, HLIPL, IPR, FXIDX and CVCF
  are polled; raw capture windows at the start, the loop wraps and the stop. Variants
  A-J mono, K-M stereo pairs, N the half loop interrupt. `/CACHE5`: only K-N.
- `/SERR`: the legacy I/O capture and SERR# through port 61h with the NMI masked
  (nothing calls DOS while it is masked). It runs last, being the one part that could
  hang a machine.
