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

The tunnel is used if both are connected.

`ipxtest.py` runs `S` and `C` in two instances without a window and checks that both
print PASS:

    ipxtest.py [--link tunnel|ethnet] [--server MACHINE] [--client MACHINE] [--core CORE]

With `--restart jump` or `--restart reset` the client boots another system first, which restarts the PC with a jump to
the reset vector or with a reset (not on PC-98).

With `--server pc98` or `--client pc98` it tests PC-98 mode.

One side can also be a machine with a real IPX driver for the NE2000 card
(`ipx=false`), connected with ETHNET. Use `IPXTEST D` instead of `C` there. Tested
with:

- Novell ODI: `LSL` 2.11, `NE2000` 1.54, `IPXODI` 3.00 in the DOSBox-X DOS kernel,
  with the frame types Ethernet_802.3, Ethernet_802.2 and Ethernet_II in `NET.CFG`
- `IPXODI` 3.00 on the built-in ODI interface (`odi=true` in `[ne2000]`), with the same
  frame types
- `MSIPX` of Windows for Workgroups 3.1 (NDIS) in MS-DOS 5, with MediaType
  Novell/Ethernet and Ethernet_II in `PROTOCOL.INI`. Run `NET START NETBIND` first.
- `MSIPX` on the built-in NDIS interface (`ndis=true` in `[ne2000]`), with the same
  MediaTypes. Load `MSIPX.SYS` with `DEVICE`, then run `NETBIND` and `MSIPX.COM`.

A driver that has not sent anything only sees packets of its own frame type, so set
`ethernet frame type` in `[ipx]` if the machine with the driver runs `IPXTEST S`.

`IPXTEST P` on one machine and `IPXTEST L` on others that use different frame types
check that each gets every broadcast exactly once (32h packets).
