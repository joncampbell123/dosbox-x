# ACPI test for DOS

`ACPITEST.COM` checks the ACPI emulation (`acpi=1.0` to `4.0a` in [dosbox]) from real mode:
table checksums, the layout of the tables (1.0 or 2.0 and later, by the revision of the RSD PTR), the tables in the E820h memory map, ACPI_ENABLE/SCI_EN, the GPE0 block, byte, word and dword access to the PM1 registers, the PM timer
and TMR_STS, and that the SCI comes once for each event and is released.

    nasm -f bin -o ACPITEST.COM acpitest.asm

- `ACPITEST` runs the checks (about 5 seconds) and writes `DSDT.AML`, `FACP.AML`, `RSDT.AML` and, with
  ACPI 2.0 and later, `XSDT.AML` and `FACP2.AML` (the FACP of the XSDT). Decompile them on the host with `iasl -d DSDT.AML FACP.AML` (package acpica-tools).
- `ACPITEST W` waits up to 10 seconds for the power button (mapper shortcut "APM/ACPI power button").
- `ACPITEST O` powers off with S5; DOSBox-X must exit.
- `ACPITEST R` resets the machine with the reset register (ACPI 2.0); it must start again.
- `ACPITEST S` is for save states: it sets the registers and the global lock, runs for 15 seconds and
  checks them. Save a state meanwhile, load it in another DOSBox-X with the same settings, and the
  program finishes there.
- `ACPITEST B` enters standby (S1) and waits for a key or the power button.

Every line must end in `OK`. Run it without EMM386.

The lines `Setup:` say where the RSD PTR, the RSDT, the registers and the EBDA are, which IRQ the SCI has, and how much
conventional memory INT 12h and E820h report (KB and bytes, in hexadecimal). `facp`, `boot`, `madt` and `facs` are the revision
and the boot flags (IAPC_BOOT_ARCH) of the newest FACP, the revision of the MADT, 0 without an APIC, and the version of the FACS.
Before it, the program writes ACD1DB60h to the debug port (`\DBGV` in the DSDT, the I/O base + 20h), which DOSBox-X logs
with `misc=debug` in [log].

## All settings

    acpitest.py [--dosbox PATH] [--core CORE ...] [--keep]

Runs `ACPITEST` with values of `acpi sci irq`, `acpi iobase`, `acpi rsd ptr location` and `acpi reserved size`, also with
ones that cannot be used (a message in the log and the default), and loads a save state with the same and with another
`acpi iobase`. About 40 seconds for one core. Needs nasm and a DOSBox-X with the debugger.
