# Reading the timer chip

`pitlatch.c` is a DOS program that reads counter 2 of the 8254 in the ways an interrupt handler or another thread can
disturb a program that reads the same counter: between the read-back or latch command and the bytes of the count. It prints
for each case which byte came back: `S` status, `L` low and `H` high byte of the count, and what is expected.

A program that is interrupted gets a wrong count once, on a real chip too. The bytes must not stay in the wrong order for the
commands after it. DOSBox-X did that until 2026-12-28 ("interrupted before the status", "half a count without latch"). The
clock of the HX DOS extender (GetTickCount() with more than one thread) was up to 27 ms wrong because of it.

    wcl -bt=dos -ms -fe=pitlatch.exe pitlatch.c

It needs a PC with an 8254 (AT or later; the 8253 of the PC and XT has no read-back command) and plain DOS, and takes less than
a second. Exit code 1 if a case differs. **The expected results come from the data sheet and the timer emulation of Linux
KVM. The program has not been run on a real chip yet.**
