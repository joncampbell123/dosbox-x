# pcistate

Save state test for the PCI configuration space, the edge/level control
registers of the interrupt controller and the time stamp counter.

`pcistate.py` builds `PCISTATE.COM` from `pcistate.asm` (needs nasm), runs it in
DOSBox-X, saves a state and loads it in the same session and in new ones, on and
from each CPU core. The program sets BAR 0 of the S3 and the Voodoo, the PIRQ
registers of the PIIX4 bridge, ports 4D0h/4D1h and the time stamp counter, and
reads them back all the time. Takes about half a minute; exit status 0 if all pass.

    python3 pcistate.py [--dosbox PATH] [--from CORES] [--to CORES] [--keep]

DOSBox-X has to be built with the debugger (the script uses `mcp_server`), and
with KVM for the KVM cores. Leave them out with
`--from normal,dynamic_x86 --to normal,dynamic_x86`.
