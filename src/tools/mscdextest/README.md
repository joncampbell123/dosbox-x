# MSCDEX, bad CD sectors and audio

    cdbad.py [--dosbox PATH] [--keep]

Makes a CD image with one bad sector (wrong EDC), as copy protections have them, and reads it with `cdbad.c`: INT 2Fh
AX=1508h, and READ LONG and READ LONG PREFETCH requests to the driver (AX=1510h), cooked and raw, alone and between good
sectors, and a sector beyond the end. Then sectors of an audio track, alone and behind the last ones of the data track: as
data they cannot be read. Then reads that go past the end of the disc: cooked they fail as a whole. The results have to be those of Microsoft's MSCDEX 2.23 with ATAPICD.SYS in MS-DOS 5.0,
measured in DOSBox-X on its emulated ATAPI drive.

Sectors that DOS reads for files and directories are not checked in DOSBox-X's own DOS, and not tested here: images that were
changed, such as translated games, often have the wrong EDC.

    cdraw.py [--dosbox PATH] [--keep]

Reads whole sectors (2352 bytes) with READ LONG from images that have only a part of them: an ISO file, and CUE sheets with 2048
and 2336 bytes a sector and a pregap that is not in the image. Sync, header, EDC and ECC have to be right; with
2336 bytes a sector all but sync and header has to be that of the image. Microsoft's MSCDEX
returned the same bytes for all three images, measured as above.

Both need Open Watcom and genisoimage and take a few seconds.
