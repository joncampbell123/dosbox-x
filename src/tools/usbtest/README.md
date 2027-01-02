# usbtest: the USB controllers and storage devices ([usb1], [usb2])

`usbtest.c` is a DOS program (32-bit, with the CauseWay extender) that has a small driver for each kind of host
controller (OHCI, UHCI, EHCI and xHCI) and for USB storage devices. It checks the registers, port reset, suspend and
frame counter, the doorbell of the EHCI controller, the commands, slots, event ring and interrupt moderation of the
xHCI controller, the control requests and descriptors, requests that a device does not support, an address without a
device, the bulk-only transport with all its error cases (short data, halted endpoints, failed commands, phase errors,
reset recovery), unplugging a drive and plugging it in again, another
disc in the CD-ROM drive, and the USB tablet: its descriptors, HID requests and
reports, and that mouse buttons go either to it or to the PS/2 mouse, depending on whether the program uses it. At the
end it reads from both drives for 4 seconds and compares all data.

`usbtest.py` builds it with Open Watcom, makes hard disk and CD-ROM images whose sectors contain their number, and
runs it in DOSBox-X without a window, with an OHCI (with `--ehci` an EHCI, with `--xhci` an xHCI) controller, a UHCI
controller, and a hard disk and a CD-ROM on each, and the tablet on the first:

    usbtest.py [--core normal|full|dynamic_x86|dynamic_rec|kvm] [--ehci | --xhci] [--savestate | --newprocess]

`--savestate` saves a state during the reads and loads it again. `--newprocess` loads it in another DOSBox-X with
copies of the hard disk images under other names (both need a build with the debugger). The images are made with
`../ahcitest/ahcitest.py`, the helper functions are those of `../audiopci/apcitest.py`. `core=simple` cannot run the
DOS extender.
