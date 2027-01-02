# lfbmove: PCI video cards move their video memory

`lfbmove.c` (32-bit DOS, Open Watcom, CauseWay) looks where the linear framebuffer of the PCI video card answers, with the
CPU, while it writes to base address register 0 and to the command register:

- after a 32-bit, a 16-bit and two 8-bit writes: at the new address, no longer at the old one;
- with memory space disabled: nowhere. After it is enabled, at the address written meanwhile;
- while the size is read (all ones in the register), and at address 0: nowhere, and back afterwards;
- after a mode set: still at the new address. The VESA BIOS reports the address of the register.

`lfbmove.py` runs it on the S3 cards and on the DOSBox Integrated Device (`machine=svga_dosbox`). It also restarts the guest,
which puts the window back to its usual place, and loads a save state with a moved window in a new DOSBox-X that has the
framebuffer elsewhere. About a minute; exit status 0 if all pass.

    lfbmove.py [--dosbox PATH] [--core CORE ...] [--keep]

Not for `core=simple`: the DOS extender needs the limit checks that this core does not make. Add `--core kvm` on a Linux host
with KVM. Address C0000000h and 90000000h have to be free; D0000000h is the Voodoo card.

In DOS: `LFBMOVE` tests and puts everything back, `LFBMOVE M` moves the window to C0000000h and leaves it there, `LFBMOVE L`
switches the framebuffer on where it is, `LFBMOVE S` shows where it is.

A guest that moves it: Linux with `reserve=0xE0000000,0x4000000` and its driver s3fb.
