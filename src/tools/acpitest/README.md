# ACPI test for DOS

`ACPITEST.COM` checks the ACPI 1.0/1.0b emulation (`acpi=1.0` or `1.0b` in [dosbox]) from real mode:
table checksums, the tables in the E820h memory map, ACPI_ENABLE/SCI_EN, the GPE0 block, byte, word and dword access to the PM1 registers, the PM timer
and TMR_STS, and that the SCI comes once for each event and is released.

    nasm -f bin -o ACPITEST.COM acpitest.asm

- `ACPITEST` runs the checks (about 5 seconds) and writes `DSDT.AML` and `FACP.AML`. Decompile them
  on the host with `iasl -d DSDT.AML FACP.AML` (package acpica-tools).
- `ACPITEST W` waits up to 10 seconds for the power button (mapper shortcut "APM/ACPI power button").
- `ACPITEST O` powers off with S5; DOSBox-X must exit.

Every line must end in `OK`. Run it without EMM386.
