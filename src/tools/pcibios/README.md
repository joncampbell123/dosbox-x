# pcibios

    python3 pcibios.py [--dosbox PATH] [--core CORE ...]

Test for the PCI BIOS. `PCIBIOS.COM` (from `pcibios.asm`, needs nasm) calls its functions through INT 1Ah AH=B1h in real mode
and through the entry point for 32-bit protected mode that AX=B101h returns in EDI. Both have to return the right values and
the same: the installation check, searches for devices and classes that are there and that are not, the invalid vendor ID
FFFFh, reading and writing the configuration space, and functions that DOSBox-X does not support. With `pci bios protected
mode entry point=false` there must be no entry point. Takes a few seconds; exit status 0 if all pass.

`PCIBIOS` without arguments only reads and can run on a real PC, in real mode without EMM386. It prints the registers EAX,
EBX, ECX, EDX, EDI and the carry flag after each call: `R` for INT 1Ah, `P` for the entry point, there with the difference of
ESP after the call as the last number. Many BIOSes have no entry point, as it is not in later versions of the specification;
the program says so then. `PCIBIOS W` also writes to the PCI to ISA bridge at device 6. That is only for DOSBox-X.
