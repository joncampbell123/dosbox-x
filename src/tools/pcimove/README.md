# pcimove: PCI devices move their I/O ports and memory

`pcimove.c` (DOS, Open Watcom) finds the I/O base address registers of all PCI devices, writes other addresses to them and
looks where the devices answer:

- after a 32-bit, a 16-bit and two 8-bit writes: at the new ports, no longer at the old ones;
- with I/O space disabled in the command register: nowhere. After it is enabled, at the address written meanwhile;
- after the size of the range was read while the device was enabled;
- a device that moves past another one leaves it alone. A 32-bit write must not take effect byte by byte: with the new low
  byte and the old high byte the device would be on the ports of the other one for a moment, which then lost them;
- two devices at the same ports: when either of them goes away, the other one still answers there.

`pcimmove.c` (32-bit DOS, CauseWay, not for `core=simple`) does the same with the memory ranges of the PCI devices: HD Audio,
AHCI, OHCI, EHCI, BT-948 and RTL8139. The video cards have a test of their own, `src/tools/lfbmove`.

`pcimove.py` runs them with three sets of devices, on the normal core and dynamic_x86, and checks that moved devices are at
the same place after a save state was loaded in a new DOSBox-X. About a minute; exit status 0 if all pass.

    pcimove.py [--dosbox PATH] [--core CORE ...] [--keep]

In DOS: `PCIMOVE` tests and puts everything back, `PCIMOVE M` moves all devices to 5000h and up and leaves them there,
`PCIMOVE S` shows where they are. `PCIMMOVE` has the same options, it moves them to C0000000h and up.
