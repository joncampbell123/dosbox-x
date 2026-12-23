# ACPI test for DOS

`ACPITEST.COM` checks the ACPI emulation (`acpi=1.0` to `2.0c` in [dosbox]) from real mode:
table checksums, the layout of the tables (1.0 or 2.0, by the revision of the RSD PTR), the tables in the E820h memory map, ACPI_ENABLE/SCI_EN, the GPE0 block, byte, word and dword access to the PM1 registers, the PM timer
and TMR_STS, and that the SCI comes once for each event and is released.

    nasm -f bin -o ACPITEST.COM acpitest.asm

- `ACPITEST` runs the checks (about 5 seconds) and writes `DSDT.AML`, `FACP.AML`, `RSDT.AML` and, with
  ACPI 2.0, `XSDT.AML` and `FACP2.AML` (the FACP of the XSDT). Decompile them on the host with `iasl -d DSDT.AML FACP.AML` (package acpica-tools).
- `ACPITEST W` waits up to 10 seconds for the power button (mapper shortcut "APM/ACPI power button").
- `ACPITEST O` powers off with S5; DOSBox-X must exit.
- `ACPITEST R` resets the machine with the reset register (ACPI 2.0); it must start again.
- `ACPITEST S` is for save states: it sets the registers and the global lock, runs for 15 seconds and
  checks them. Save a state meanwhile, load it in another DOSBox-X with the same settings, and the
  program finishes there.
- `ACPITEST B` enters standby (S1) and waits for a key or the power button.

Every line must end in `OK`. Run it without EMM386.
