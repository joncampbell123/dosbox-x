# ATAPI CD-ROM drive

## The read error recovery page

    cdretry.py [--dosbox PATH] [--core CORE] [--keep]

`cdretry.c` sends packet commands to the drive (secondary master, PIO) with a CD image that has one bad sector (wrong EDC, as
in `../mscdextest`):

- MODE SENSE of page 01h: current values, those that can be changed, defaults; the defaults again after DEVICE RESET
- READ(10) and READ CD of the bad sector fail with 3/11h, the sector after it can be read
- MODE SELECT of the retry count: the time that the drive needs to give up with 0, 3 and 100 retries
- with DCR (no EDC and ECC) the bad sector is returned as it is, without an error
- a command after a failed one works without a REQUEST SENSE in between

The meaning of the page is that of SCSI-2, 14.3.3.3. Needs Open Watcom and genisoimage, takes about 15 seconds.

## Tracks and sector formats of images

    cdtrack.py [--dosbox PATH] [--keep] [FORMAT ...]

Makes a CD with a data track and three audio tracks, as CUE/BIN, CHD and MDS/MDF, with the data in all sector formats of
these (2048, 2336, 2352 and 2448 bytes, mode 1 and 2). `mdf-` mounts the .mdf file with the .mds file next to it, `mds2-` has
two sessions, `mdsx-` and `mdfx-` are split into .mdf, .md1 and .md2, in the middle of a sector. `mdn-` (.mdf, .md1, .md2) and
`mdl-` (.md0, .md1, .mdf) have only the data track and no .mds file with the names. One track has its pregap in the file (not with MDS), one has it not and has to read as silence, no track has a multiple of 4
sectors (CHD pads them). `cdtrack.c` reads the table of contents and sectors at the start and end of each track with READ(10)
and READ CD, which have to be those of the disc; a bad sector has to fail if the image has whole sectors. Reads of
several sectors that run into the bad sector or into the audio track have to return the sectors in front of it and then the
error with its address, and one between the two sessions has to fail with 5/21h. The working directory has other files with the
names that are in the CUE sheet: those next to the sheet have to be used. Takes about 10 seconds.

## Images without their end

    cdshort.py [--dosbox PATH] [--keep]

Mounts ISO, CUE, CHD, MDS and MDF images of which 0 to 500 sectors at the end are missing: with more than 150 there has to be a
message in the log. Up to 150 are often only padding, which complete images do not have either (Windows 98). Needs genisoimage,
takes a few seconds.

## Another image in the drive

    cdswap.py [--dosbox PATH] [--core CORE] [--keep]

`cdswap.c` replaces the image of a CD-ROM drive without a drive letter (`IMGMOUNT :ide:2m FILE -replace`), on IDE and on SCSI
(through the ASPI manager). The next command has to fail with 6/28h, medium changed, and then the new disc is read. Then the disc is replaced while
the tray is locked, and the program ejects it as Windows does: the new disc has to stay in the drive, a second eject takes it out.
SATA and
USB are tested in the same way by `../ahcitest` and `../usbtest`. Takes about 5 seconds.

`atapi.h` has the packet commands for these programs.
