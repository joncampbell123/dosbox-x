# HPET

`hpettest.c` is a DOS program that tests the High Precision Event Timer (`hpet=true`, needs `acpi`) in real mode: the counter
(halted, carry between its halves, speed against the BIOS clock), the legacy replacement (timer 0 periodic on IRQ 0, timer 1
once on IRQ 8, and no interrupts of the PIT in that time), and timer 2 on pin 20 of the I/O APIC, level and edge triggered, if
there is one (`cputype=opteron` or `core_i7`). Exit code 1 if something is wrong, 2 if there is no HPET. About 5 seconds.

    wcl -bt=dos -ms -3 -fe=hpettest.exe hpettest.c

It has not been run on a real PC. There it needs plain DOS without a memory manager, and many BIOSes leave the HPET off.

    hpetstate.py [--dosbox PATH] [--core CORE ...]

saves a state while the HPET is running and loads it in a new DOSBox-X: the interrupts have to go on with the counter. Needs a
DOSBox-X with the debugger, takes about 25 seconds.
