# PKTTEST: packet driver test

`pkttest.asm` (DOS, `nasm -f bin -o PKTTEST.COM pkttest.asm`) tests a DOS packet
driver: the built-in one of the DOSBox-X DOS kernel (`packet driver=true` in
`[ne2000]`) or any other.

- `PKTTEST T` calls the functions with good and bad arguments and prints AX, BX,
  CX, DX and the carry flag (C) after each. Compare the output with the one of the
  Crynwr driver (`packet driver=false`, then `Z:\SYSTEM\NE2000 0x60 irq iobase`).
  The handles differ, and the built-in driver can also set the receive mode with
  more than one handle open, and modes other than 3.
- `PKTTEST S` in one DOSBox-X and `PKTTEST C` in another, connected with ETHNET:
  the client finds the server with a broadcast, sends it packets of 60 to 1514
  bytes and compares the answers. The last line is PASS or FAIL, and the
  errorlevel is 1 for FAIL.
