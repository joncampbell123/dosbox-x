# scsitest: the SCSI host adapters ([scsi] section)

`scsitest.c` is a DOS program that programs the Adaptec AHA-1542B directly: adapter commands, mailboxes,
SCSI commands with and without scatter/gather lists, errors with automatic sense data, the selection
time-out, two commands at once, aborts and a bus reset.

`scsidisk.c` tests the hard disk on the SCSI bus with either card: the commands and their data, sense data,
the write cache, and that INT 13h sees the same disk. With the Adaptec AHA-1520 it takes the bus through its
phases itself, and also tests messages, the FIFO, the bit bucket and the interrupt of that card.
With the AMD Am53C974 (`disk974`) it finds the card on the PCI bus and tests its commands, bus master DMA with and
without a page list, and interrupts.
`disk1520pnp` is the Plug & Play card: the program finds it with the ISA Plug & Play protocol, moves it to other
resources, and moves the data with the 32-bit data port of the AIC-6360.
`disk1542cp` is the AHA-1542CP: found and moved in the same way (I/O, IRQ and DMA), then the commands that it has more than
the AHA-1542B, and the disk through its mailboxes. `--test cdrom --type aha1542cp` runs the test of the AHA-1542B on it.

`bt948.c` tests the BusLogic BT-948: the PCI configuration space, the registers in I/O space, in memory and at the ISA
address, the adapter commands that the AHA-1542 does not have, mailboxes with 32-bit addresses, data above 16 MB, long
scatter/gather lists and strict round robin. `--test disk1542 --type bt948` tests its mode with the structures of the
AHA-1542.

`aspitest.c` tests an ASPI manager under DOS: the one built into DOSBox-X (`aspi` in the [scsi] section), or with
`--driver FILE` Adaptec's ASPI4DOS.SYS (`--type aha1542b`, the default) or ASPI2DOS.SYS (`--type aha1520`), or
BusLogic's BTDOSM.SYS (`--type bt948`). What the managers may do differently is printed as "info", so the outputs can
be compared.

`aspiwin.c` is the same in short for Windows 3.1 (WINASPI.DLL). It is not run by the script: the build and the start are
in the file. It needs a Windows with WINASPI.DLL and VASPID.386, and the CD-ROM image that `scsitest.py --keep` leaves.

`scsitest.py` builds one of them with Open Watcom, makes a CD-ROM image with known contents and an empty hard
disk image, and runs the program in DOSBox-X without a window:

    scsitest.py [--test aspi|cdrom|disk1542|disk1542cp|disk1520|disk1520pnp|disk974|bt948] [--core normal|dynamic|kvm] [--savestate]
                [--type CARD] [--driver FILE] [--timeout SECONDS]

`--savestate` saves a state while the program moves a lot of data and loads it again (needs a build with the
debugger). The helper functions are those of `../audiopci/apcitest.py`.
