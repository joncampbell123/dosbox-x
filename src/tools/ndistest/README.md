# NDISTEST: Microsoft NDIS 2.0 test

`ndistest.asm` (DOS, `nasm -f bin -o NDISTEST.COM ndistest.asm`) is a protocol
driver that tests an NDIS 2.0 Protocol Manager (`PROTMAN$`) with a network card
driver: the built-in ones of the DOSBox-X DOS kernel (`ndis=true` in `[ne2000]`)
or any other. It registers itself, binds to the first card, and removes itself at
the end if the Protocol Manager can do that. It needs a `PROTOCOL.INI`, but no
section of its own.

- `NDISTEST T` calls the functions of the Protocol Manager and of the card driver
  with good and bad arguments and prints the result codes and tables. Compare the
  output with the one of Microsoft's `PROTMAN.DOS` 2.1 and `NE2000.DOS` (Windows for
  Workgroups 3.1). Known differences:
  - `PROTMAN.DOS` supports the path of `PROTOCOL.INI` and removing drivers only with
    settings in its section, and it binds only once;
  - the built-in driver supports the interrupt request, 16 multicast addresses
    instead of 8, and is open from the start, `NE2000.DOS` has to be opened;
  - result codes for multicast addresses, buffer sizes and flags in the tables.
  With `NE2000.DOS` the output ends after "Release", before the transmit limits. The
  reason is not known.
- `NDISTEST S` in one DOSBox-X and `NDISTEST C` in another, connected with ETHNET:
  the client finds the server, sends it packets of up to 1514 bytes and compares the
  answers, then sends 10 packets at once. The last line is PASS or FAIL, and the
  errorlevel is 1 for FAIL.
  - A second argument `D` leaves the indications disabled until IndicationComplete,
    `M` finds the server with a multicast address (both sides).

`NE2000.DOS` reads a wrong station address if the last byte is 42h ("B"): it looks
for the "BB" or "WW" at the end of the address PROM to find out the type of the slot.
Use another `macaddr`.
