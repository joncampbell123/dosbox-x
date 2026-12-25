# irqshare: two PCI devices on one IRQ

`irqshare.c` is a DOS program (32-bit, with the CauseWay extender) that lets the AC'97 and the HD Audio
controller request the same interrupt. The request must stay until both have stopped, and a handler that
serves one device at a time must be called for each.

`irqshare.py` builds it with Open Watcom and runs it in DOSBox-X without a window:

    irqshare.py [--core normal|dynamic|kvm] [--irq N] [--savestate]
