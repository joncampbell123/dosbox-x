# ATAPI CD-ROM drive: the read error recovery page

    cdretry.py [--dosbox PATH] [--core CORE] [--keep]

`cdretry.c` sends packet commands to the drive (secondary master, PIO) with a CD image that has one bad sector (wrong EDC, as
in `../mscdextest`):

- MODE SENSE of page 01h: current values, those that can be changed, defaults; the defaults again after DEVICE RESET
- READ(10) and READ CD of the bad sector fail with 3/11h, the sector after it can be read
- MODE SELECT of the retry count: the time that the drive needs to give up with 0, 3 and 100 retries
- with DCR (no EDC and ECC) the bad sector is returned as it is, without an error
- a command after a failed one works without a REQUEST SENSE in between

The meaning of the page is that of SCSI-2, 14.3.3.3. Needs Open Watcom and genisoimage, takes about 15 seconds.
