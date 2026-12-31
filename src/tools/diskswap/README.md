# diskswap

    python3 diskswap.py [--dosbox PATH]

Several disk images for one drive: each floppy drive has its own list of disks. In DOS with `IMGSWAP`, and in a booted
guest (`swapboot.asm`) with the hotkeys: Host+O and Host+Shift+O change the disks of all drives that have a list,
Host+Ctrl+O the one in drive A:, Host+Alt+O the one in drive B:. Needs nasm, and Xvfb and xdotool for the hotkeys.
Takes about half a minute; exit status 0 if all pass.
