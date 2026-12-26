# statedisk

Save state test for the hard disk image and the linear framebuffer of the S3.

`statedisk.py` builds `STATEDSK.COM` from `statedisk.asm` (needs nasm), runs it in
DOSBox-X, saves a state and loads it in a new session. The program moves the
framebuffer to F0000000h and reads it and a sector of the first hard disk (INT 13h)
all the time; both have to go on. The image has no FAT file system. The new session has
the same image mounted, the same with its full path, a renamed copy, or an unrelated
disk (which the guest must not get). Takes about a minute; exit status 0 if all pass.

    python3 statedisk.py [--dosbox PATH] [--cores CORES] [--keep]

DOSBox-X has to be built with the debugger (the script uses `mcp_server`), and with KVM
for that core.
