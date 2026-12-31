# emspaging: the EMS page frame after protected mode with paging

    nasm -f bin -o EMSPAGE.COM emspage.asm
    emspage

A DOS program (386) that maps two EMS pages, turns paging on, does something there (a BIOS call, port
reads, nothing for a while), goes back to real mode and reads or writes the page frame at once, as a
program with a DOS extender could. Needs `ems=true`, `emsboard` or `emm386`, and no virtual 8086 mode. Expected:
`OK` in all six lines, on every core; the exit code is 1 otherwise.

The KVM core failed it until 2026-12-28: the guest changes CR0 without an exit, and the memory slots
of the page frame followed the paging state that DOSBox-X had seen last. The program read the memory below the
EMS pages, and what it wrote was lost.
