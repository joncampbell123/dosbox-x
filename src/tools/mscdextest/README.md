# MSCDEX, bad CD sectors and audio

    cdbad.py [--dosbox PATH] [--keep]

Makes a CD image with one bad sector (wrong EDC), as copy protections have them, and reads it with `cdbad.c`: INT 2Fh
AX=1508h, and READ LONG and READ LONG PREFETCH requests to the driver (AX=1510h), cooked and raw, alone and between good
sectors, and a sector beyond the end. Then sectors of an audio track, alone and behind the last ones of the data track: as
data they cannot be read. The results have to be those of Microsoft's MSCDEX 2.23 with ATAPICD.SYS in MS-DOS 5.0,
measured in DOSBox-X on its emulated ATAPI drive.

Sectors that DOS reads for files and directories are not checked in DOSBox-X's own DOS, and not tested here: images that were
changed, such as translated games, often have the wrong EDC.

Needs Open Watcom and genisoimage, takes a few seconds.
