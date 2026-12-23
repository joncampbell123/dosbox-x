# IPXTEST: IPX between two DOSBox-X instances

`ipxtest.asm` (DOS, `nasm -f bin -o IPXTEST.COM ipxtest.asm`) tests the IPX
interface of the DOSBox-X DOS kernel (`ipx=true`). Start `IPXTEST S` in one
instance and `IPXTEST C` in the other. The client finds the server with a
broadcast, sends it packets of 1 to 1024 bytes and compares the answers, their
length, the source node in the ECB and the number of event service routine calls.
`IPXTEST F` sends 50 broadcasts without waiting. `IPXTEST N` checks that sending fails without a connection. The last line is PASS
or FAIL, and the errorlevel is 1 for FAIL.

The instances can be connected in two ways:

- IPX tunnel: `IPXNET STARTSERVER port` and `IPXNET CONNECT host port`
- NE2000 Ethernet emulation: `ne2000=true` and `backend=ethnet` in `[ne2000]`, then
  `ETHNET STARTSERVER port` and `ETHNET CONNECT host port`. The address that is
  printed ends with the MAC address of the card.

The tunnel is used if both are connected. It has not run with a real IPX driver.
