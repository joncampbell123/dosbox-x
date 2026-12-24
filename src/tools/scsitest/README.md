# scsitest: the SCSI host adapter ([scsi] type=aha1542b)

`scsitest.c` is a DOS program that programs the Adaptec AHA-1542B directly: adapter commands, mailboxes,
SCSI commands with and without scatter/gather lists, errors with automatic sense data, the selection
time-out, two commands at once, aborts and a bus reset.

`scsitest.py` builds it with Open Watcom, makes a CD-ROM image with known contents, and runs the program in
DOSBox-X without a window:

    scsitest.py [--core normal|dynamic|kvm] [--savestate]

`--savestate` saves a state while the program reads from the disc and loads it again (needs a build with the
debugger). The helper functions are those of `../audiopci/apcitest.py`.
