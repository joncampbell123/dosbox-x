# pastest

Test of the DOS driver for the Pro AudioSpectrum cards that is built into DOSBox-X (`src/hardware/pasdrv.cpp`, `[sblaster]`
`pas driver`), and of the cards with Media Vision's own driver, MVSOUND.SYS.

    pastest.py --type pas16                       the built-in driver
    pastest.py --type pas16 --irq 7 --dma 5       with other settings
    pastest.py --type pas16 --driver MVSOUND.SYS --options "D:3 Q:7"

`pastest.c` is the DOS program (Open Watcom). It calls INT 2Fh AX=BC00h and up, the function table, and the device MVPROAS
with its commands, and plays a sound with the IRQ and DMA channel that the driver reports. Without arguments it runs all of
it. The parts are `functions`, `device`, `blocks` (INT 2Fh AX=BC05h, the commands in binary form) and `keys` (the volume keys
Ctrl+Alt+U, D and M, given to the keyboard controller). It writes PASTEST.LOG. Lines with "info" may differ between the
drivers. The runner starts all parts at the same time, or those after `--parts`.

`--levels` plays FM music and digital sound at 100%, 50% and 0% on all three cards and records them. The cards have to be
equally loud, 0% and the mute key silent. With MVSOUND.SYS the levels differ, it has other defaults and steps.

`--record` records the 1 kHz tone of `[sblaster]` `recording source` with the PCM of the card: 8 bit mono and stereo, and 16
bit on the PAS 16. Pitch, level, noise, speed and the number of interrupts have to be right.

`--mixer` plays FM music, an audio track and the PC speaker and records them together with the 1 kHz tone, with different
settings of the input mixer. Only what is on the input mixer may be in the recording, with its level there. The volume does not
matter.

`--direct` plays and records tones without DMA, through the ports F88h and F89h, on all three cards: clocked by the sample
interrupt, by the timer of the PC, or by polling the status. Pitch, level, noise, the sides and the number of interrupts have
to be right. Together with `--savestate` it tests save states while such a tone plays.

`--savestate` tests save states instead. The program plays a tone and sets unusual registers, the runner saves a state, and
the program changes everything. The state is loaded in the same DOSBox-X, and in a new one that was started with another IRQ
and DMA channel. Registers, interrupts and the level of the sound have to be as before.

## Results with MVSOUND.SYS (not part of DOSBox-X)

- 3.15 on the PAS 16: no errors.
- 3.24: in the emulation all mixer commands of the device go to the left Sound Blaster input whatever source they name, so
  "SET OUTPUT MIXER LEFT FM" and "FROM, TO, IN" fail. The functions of the table are right.
- 3.24: AX=BC05h works, except for the mixer: SET always sets 0, and GET does not return. So the part `blocks` stops there.
- 3.24 on the original card and the Plus: "GET VOLUME LEVEL" after "RESET" does not return. The reason is not known. The
  part `functions` passes. The options have to be those of the card: the original one has jumpers, so its `D:` and `Q:` are
  `dma=` and `irq=` of `[sblaster]`.
