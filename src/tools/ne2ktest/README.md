# NE2KTEST: link status of the NE2000 emulation

`ne2ktest.asm` (DOS, `nasm -f bin -o NE2KTEST.COM ne2ktest.asm`) programs the
registers of a card at 300h directly, without a driver. Each command does one step
and prints PASS or FAIL (errorlevel 1): start (`S`) and stop (`P`) the card, power
it down (`D`) and up (`W`), wait for the link to be up (`U`) or down (`N`), send a
frame with (`T`) or without a link (`E`: sent, with "carrier sense lost"), wait for a frame of another card
(`R`), check that the card is an original NE2000 (`O`).

On PC-98 it uses an LGY-98 at 10D0h. `L` checks the ports that only this card has
(vendor ID, both resets, EEPROM) and `I` prints the interrupt setting in the EEPROM.

`../nettest.py` runs this test, `pkttest`, `oditest` and `ndistest` in two instances
without a window, on an IBM PC or in PC-98 mode (`--server pc98 --client pc98`).

For the link speed (`ETHNET ... -speed`), `B` sends 200 frames of 1514 bytes and `C`
counts the frames that come from another card. Both print the time: 200 frames take
246 ms at 10 Mbit/s and 2461 ms at 1 Mbit/s (measured in steps of 55 ms).

For the link, use two DOSBox-X instances with `ne2000=true` and `backend=ethnet`,
connected with `ETHNET STARTSERVER` and `ETHNET CONNECT`. The link is up while the
card in the other instance is started. `D`, `W`, `U` and `N` need
`card type=rtl8019as` (or `rtl8019aspnp`, `rtl8029as`), because the original NE2000 has no link status: there, a
missing link shows only as a lost carrier in the transmit status. It has not run on a real card.
