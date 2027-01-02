# ahcitest: the SATA controller ([sata] type=ich9)

`ahcitest.c` is a DOS program (32-bit, with the CauseWay extender) that programs the AHCI controller and the
drives on it directly: registers, link and signatures, IDENTIFY, PIO and DMA transfers with scattered memory,
the frames in memory, 32 commands in the list at once, queued commands (NCQ) and their error log, errors and the
recovery from them, software reset and COMRESET, and an ATAPI CD-ROM drive, also another disc in it.

`ahcitest.py` builds it with Open Watcom, makes a hard disk and a CD-ROM image whose sectors contain their
number, and runs it in DOSBox-X without a window:

    ahcitest.py [--core normal|full|dynamic_x86|dynamic_rec|kvm] [--msi] [--savestate | --newprocess]

`--msi` uses message signaled interrupts instead of the IRQ, on a Pentium III with an APIC.
`--savestate` saves a state during the queued reads and loads it again. `--newprocess` loads it in another
DOSBox-X with a copy of the hard disk image under another name (both need a build with the debugger). The helper
functions are those of `../audiopci/apcitest.py`. `core=simple` cannot run the DOS extender.
