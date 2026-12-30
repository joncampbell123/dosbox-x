# Save states during calls of DOSBox-X's DOS kernel and BIOS

For some calls the DOS kernel of DOSBox-X runs guest code (INT 1Ah for the time, INT 16h for a key) in an emulation loop of
its own, on the host's stack, which a save state does not contain. Short calls have to be over before a state is saved or
loaded. A call that waits for a key is saved as it was before the call, with the part of a line that has been typed, and
loading a state leaves the calls of the program it replaces.

    savestatetest.py [--dosbox PATH] [--core CORE ...] [--what XY ...] [--extra LINES] [--pc98] [--keep]

Each run saves a state at a random time, loads it in the same DOSBox-X and in a new one, and checks that the program
goes on where it was saved, that its input call returns the right keys, and that DOSBox-X comes back to the DOS prompt.
X is what `savestat.c` does while the state is saved, Y while it is loaded: `d` reads the time in a loop, `8`, `1`, `3`,
`a` and `c` wait for a key in INT 21h AH=08h, 01h, 3Fh, 0Ah and 0Ch, `k` in INT 16h (not on a PC-98), `p` and `b` are `3` and `a` with one key typed
already, `s` beeps, where each beep is a call of 300 to 500 ms. `--pc98` runs it in PC-98 mode, with three more letters
for the line template of AH=0Ah: `e` after ESC S (F1), `f` after ESC, `g` after ESC T (F2), which waits for a character.
With `i` as a third letter the state is saved at a breakpoint in the program's timer interrupt handler. `odi` saves at
one in an INT 10h hook during screen output, where the call cannot be done again: that state must only load at that
stop. With `P` for Y the new DOSBox-X loads the state at the DOS prompt, with `forceloadstate=true`. With `B` it has
booted another system from a floppy disk image, and resets the machine to get its own DOS back for the state. `--extra`
adds configuration lines, for example `'[dos]\ndos idle api=true'` or `'[dos]\nems=emm386'`. Four runs at a time, about
15 seconds for each four.

Needs a DOSBox-X with the debugger and Open Watcom (`WATCOM`, default `~/src/open-watcom-v2/rel`).

core=kvm shows the problem best, since the guest spends most of its time in callbacks there: without the wait about half
of the runs fail.

# The time stamp counter across a save state

    tscjump.py [--dosbox PATH] [--core CORE ...] [--memsize MB]

`tscjump.asm` compares the time stamp counter with the BIOS timer while a state is saved, and after loading it in a new
DOSBox-X. The guest must not see the time that this takes, which core=kvm has to take care of, since its counter is that of
the host. Up to 250 ms are allowed for the stop in the debugger. The output goes to COM1, so this tests open COM ports too.
Needs nasm, takes about 25 seconds.

# A drive whose image file is gone

    drivegone.py [--dosbox PATH] [--core CORE ...]

Loads a state in a new DOSBox-X after the image file of drive D: (a CD-ROM or a floppy disk) was removed. `drivegone.asm`
reads a file of drive E:, which comes after D: in the state, through an open handle and by a name in the current directory.
It has to go on, and the log has to say that D: is missing. Before 2026-12-28 DOSBox-X crashed. Needs a DOSBox-X with the
debugger, nasm, genisoimage and mtools, takes about 40 seconds.

# An image transfer to the S3 ViRGE

    virgexfer.py [--dosbox PATH] [--core CORE ...]

`virgexfer.asm` sends an image to the ViRGE again and again, slowly, and compares the video memory after each. The state is
saved in the middle of an image and loaded in the same DOSBox-X, while another image is on its way, and in a new one. The
rest of the image has to arrive. Before 2026-12-28 it was lost. Needs a DOSBox-X with the debugger and nasm, takes about 30
seconds.
