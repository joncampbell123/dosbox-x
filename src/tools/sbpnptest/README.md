# sbpnptest: a Plug & Play Sound Blaster moves its I/O ports

`sbpnp.c` (DOS, Open Watcom) does what an operating system does with an ISA Plug & Play card: it finds Creative's card, switches
a logical device off, writes other I/O ports to registers 60h-65h and switches it on again. Then it looks which ports answer.

    run.sh [dosbox-x binary] [AWE32 ROM file]

runs it with all Plug & Play types of `sbtype`, on the dynamic core, and after a restart of the guest. The wavetable of the
EMU8000 cards is only there, and tested, with the ROM file (`awe32.raw`).

    SBPNP          moves everything, checks each step, puts it back
    SBPNP S        shows the cards and where they answer, changes nothing
    SBPNP M b m f  moves the DSP to b, the MPU-401 to m and the FM ports to f (hex, 0 = none), and leaves them there
    SBPNP R        resets the logical devices and shows them

`sbpnp2.c` has two cards (`[sblaster]` and `[sblaster2]`), a GUS and an NE2000. It finds the cards by serial isolation, moves
each of them, onto the ports of the other one, of the GUS and of the NE2000 and away again, and checks who answers.

What it expects:

- DSP, mixer and the FM ports of the Sound Blaster range (base+0 to 3, +8 and +9) move together and answer at one place only.
  With the audio device inactive they and 388h are silent. 388h has a range of its own, which can be missing.
- A base takes effect with the low byte, which comes second.
- The MPU-401 and the game port move if the card gives them a port. Without one, or while the card is inactive, they stay where
  `[midi]` and DOSBox-X put them. A real card would be silent, but they are devices of their own here, and Windows can have
  them as such ("MPU-401 Compatible", "Gameport Joystick").
- One card, also after a restart of the guest (older versions had one more after each).
- Two cards have different serial numbers, also if they are of the same type, and only the selected one moves.
- A device whose ports a card was moved onto answers again when the card moves away.

In Windows 95 and 98: Device Manager, the Sound Blaster, Resources, without "Use automatic settings", then change the range.

Two cards with `sbtype=sb16pnp` have to be two "Creative Sound Blaster 16 Plug and Play" there. The second one lists a game port
that does nothing for that: with one logical device Windows takes the card ID, CTL0024, for a wavetable device.
