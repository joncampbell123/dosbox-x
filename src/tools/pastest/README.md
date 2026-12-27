# pastest

Test of the DOS driver for the Pro AudioSpectrum cards that is built into DOSBox-X (`src/hardware/pasdrv.cpp`, `[sblaster]`
`pas driver`), and of the cards with Media Vision's own driver, MVSOUND.SYS.

    pastest.py --type pas16                       the built-in driver
    pastest.py --type pas16 --irq 7 --dma 5       with other settings
    pastest.py --type pas16 --driver MVSOUND.SYS --options "D:3 Q:7"

`pastest.c` is the DOS program (Open Watcom). It calls INT 2Fh AX=BC00h and up, the function table, and the device MVPROAS
with its commands, and plays a sound with the IRQ and DMA channel that the driver reports. Without arguments it runs all of
it, `functions` or `device` runs one part. It writes PASTEST.LOG. Lines with "info" may differ between the drivers. The
runner starts both parts at the same time.

`--savestate` tests save states instead. The program plays a tone and sets unusual registers, the runner saves a state, and
the program changes everything. The state is loaded in the same DOSBox-X, and in a new one that was started with another IRQ
and DMA channel. Registers, interrupts and the level of the sound have to be as before.

## Results with MVSOUND.SYS (not part of DOSBox-X)

- 3.15 on the PAS 16: no errors.
- 3.24: in the emulation all mixer commands of the device go to the left Sound Blaster input whatever source they name, so
  "SET OUTPUT MIXER LEFT FM" and "FROM, TO, IN" fail. The functions of the table are right.
- 3.24 on the original card and the Plus: "GET VOLUME LEVEL" after "RESET" does not return. The reason is not known. The
  part `functions` passes.
