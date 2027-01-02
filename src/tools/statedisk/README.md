# statedisk

Save state test for the hard disk image and the linear framebuffer of the S3.

`statedisk.py` builds `STATEDSK.COM` from `statedisk.asm` (needs nasm), runs it in
DOSBox-X, saves a state and loads it in a new session. The program moves the
framebuffer to F0000000h and reads it and a sector of the first hard disk (INT 13h)
all the time; both have to go on. The image has no FAT file system. The new session has
the same image mounted, the same with its full path, a renamed copy, or an unrelated
disk (which the guest must not get).

After that it boots `stateboot.asm` from the disk, as an operating system that writes to
the disk when told to. DOSBox-X has to refuse the state (with a user it asks) if the disk
was changed after saving, in the same session or before a new one, or is missing. It has
to load it if nothing was written, if the last write was just before saving, and with
`forceloadstate=true`.

Takes about a minute; exit status 0 if all pass.

    python3 statedisk.py [--dosbox PATH] [--cores CORES] [--keep]

DOSBox-X has to be built with the debugger (the script uses `mcp_server`), and with KVM
for that core.
