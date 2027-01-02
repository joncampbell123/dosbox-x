# RTLTEST: the RTL8139 network card

`rtl8139test.asm` (DOS, `nasm -f bin -o RTLTEST.COM rtl8139test.asm`) programs the
registers of the card directly, without a driver. It finds the card with the PCI BIOS.

    [dosbox]
    enable pci bus=true
    [ne2000]
    ne2000=true
    card type=rtl8139
    nicirq=10
    backend=ethnet

`RTLTEST A` needs only one DOSBox-X. It checks the chip version, the EEPROM, the write
protection, accesses of other sizes, and in loopback mode: frames of each size with all four
transmit descriptors (contents and CRC), the end of the receive ring with and without WRAP,
the address filter with multicast, the overflow, the restart of the receiver, the time that
frames take, the timer and the interrupt. It prints a line for each and then PASS or FAIL
(errorlevel 1).

For two instances that are connected with `ETHNET`, each command does one step: start (`S`)
and stop (`P`) the card, wait for the link (`U`), send a frame (`T`), wait for a frame of
another card (`R`). `../nettest.py rtl` does this without a window.

`RTLTEST L` is for save states: it sends and checks frames for ever, and counts them at
B800:0000 (32 bits).

It has not run on a real card.
