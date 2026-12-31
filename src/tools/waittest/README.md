# Waits in the BIOS

    python3 waittest.py [--dosbox PATH] [--core CORE ...]

BIOS calls that wait (`waits.asm`): for a key (INT 16h, and INT 18h of the PC-98), for a time (INT 15h AH=86h), for a byte from
a serial port (INT 14h) and for a floppy disk (INT 13h). They have to take the right emulated time, and while the guest waits
DOSBox-X has to halt the CPU instead of running through the call again and again, which took a whole host CPU at `cycles=max`,
and with `core=kvm` always. The host time is counted without that of a program that does nothing.

The first read of a floppy disk image that was mounted when DOS ran already has to take a second for the motor. It took 17
seconds until 2026-12-30, because of a wrong motor start time in the table for an empty drive.

Needs nasm, takes about 45 seconds for four cores. Run nothing else on the host that needs much of the CPU.
