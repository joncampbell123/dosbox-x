# DEVCHAIN: DOS device driver chain

`devchain.asm` (DOS, `nasm -f bin -o DEVCHAIN.COM devchain.asm`) goes through the device driver
chain that starts at the NUL device in the List of Lists (INT 21h AH=52h), and calls the
strategy and interrupt routines of the drivers itself, without INT 21h.

- `DEVCHAIN` lists the chain: address, attributes, strategy, interrupt, name.
- `DEVCHAIN T` tests each character device: it has entry points, preserves the registers,
  refuses an unknown command, answers the status commands, and DOS can open it by its name.
- `DEVCHAIN W name` writes a line of text to a device.
- `DEVCHAIN R name` reads characters until ESC and prints them as hex, waiting with the
  non-destructive read.
- `DEVCHAIN S name` prints the input status.

`T` reports drivers that accept any command, for example `$IBMADSP` (DOS/V), the CD-ROM device
of the internal MSCDEX, and the EMMXXXX0 of Windows 3.x. It has not run on a real machine.
