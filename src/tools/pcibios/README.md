# pcibios

    python3 pcibios.py [--dosbox PATH]

Test for return values of the PCI BIOS (INT 1Ah AH=B1h): the installation check, the search for a device that is there, one
that is not and the invalid vendor ID FFFFh, and functions that DOSBox-X does not support. `PCIBIOS.COM` is built from
`pcibios.asm` (needs nasm) and run in DOSBox-X. Takes a few seconds; exit status 0 if all pass.
