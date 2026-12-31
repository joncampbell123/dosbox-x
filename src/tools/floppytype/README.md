# floppytype

    python3 floppytype.py [--dosbox PATH]

What INT 13h AH=08h and the CMOS say about a floppy drive with disks of several sizes in it (`fdtype.asm`). 3.5" drives have to
be 1.44 MB drives (type 4) with 18 sectors per track in the parameter table also with a 640 or 720 KB disk, while CL has the
sectors of the disk. Windows takes the type and the table when it starts and keeps them for all disks inserted later; `FORMAT` of
MS-DOS 5.0 does not format a 720 KB disk if CL is 18. Needs nasm. Takes a few seconds; exit status 0 if all pass.
