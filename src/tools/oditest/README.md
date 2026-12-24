# ODITEST: Novell ODI test

`oditest.asm` (DOS, `nasm -f bin -o ODITEST.COM oditest.asm`) tests a Novell ODI
Link Support Layer with a network card driver: the built-in one of the DOSBox-X
DOS kernel (`odi=true` in `[ne2000]`) or any other.

- `ODITEST T` calls the functions of the LSL and of the card driver with good and
  bad arguments and prints the result codes (with "z" if the zero flag is set) and
  data. Compare the output with the one of Novell's `LSL` 2.11 and `NE2000` 1.54,
  with the four frame types in `NET.CFG` in the order of the `odi frame types`
  setting. Known differences:
  - names, addresses, the maximum of protocol stacks, and which counters exist;
  - Novell's driver has no "get multicast info", does not check the board number,
    and does not report that a packet could not be sent;
  - Novell's LSL rejects every "protocol stack filter" call for a bound stack.
- `ODITEST S` in one DOSBox-X and `ODITEST C` in another, connected with ETHNET:
  the client finds the server, sends it packets of 8 to 1492 bytes and compares the
  answers, then sends 10 packets at once. The last line is PASS or FAIL, and the
  errorlevel is 1 for FAIL.
  - A letter selects the frame type, the same on both sides: `I` = Ethernet II
    (default), `2` = 802.2, `3` = 802.3, `S` = SNAP.
  - A second letter, for example `ODITEST C IR`, selects how this side receives: `P`
    = prescan stack, `D` = default stack, `R` = a prescan stack takes the packets
    and resubmits them, `M` = the server is found with a multicast address (both
    sides).
