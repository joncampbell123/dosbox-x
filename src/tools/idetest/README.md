# IDE channels

    ideid.py [--dosbox PATH] [--exe IDEID.EXE] [--keep]

Mounts hard disks and CD-ROMs with and without `-ide`, and lets `ideid.c` ask the four places of the two IDE channels for what
is there (IDENTIFY DEVICE, IDENTIFY PACKET DEVICE):

- each drive has to be where IMGMOUNT was told to attach it, a drive number (`imgmount 3 ...`) only decides without `-ide`
- no two drives of a kind have the same serial number: Windows 2000 gives the second one no driver and no drive letter
- a hard disk as primary master and a CD-ROM as secondary master keep the serial numbers `8086` and `123456789`, so that an
  installed guest OS does not take them for new drives

Needs Open Watcom and genisoimage, takes a few seconds.
