/* SETUP.EXE's IRQ test (1C88C): the card's codec timer interrupt routed to the IRQ under test.
   IWIRQ irq      exit code 0 = passed */
#include "IWLIB.H"
#include "IWHOOK.H"

static volatile unsigned subcnt, passflag, spurious;

static void __interrupt __far isr(void) {
    unsigned char i24;
    iw_isr_gf1();
    if (inp(pcodar + 2) & 1) {                            /* 5AB24: codec CSR1R[0] */
        i24 = (unsigned char)(cr(0x18) & 0x70);
        if (i24 & 0x40) { if (++subcnt == 4) { passflag++; subcnt = 0; } cw(0x18, 0x30); }
        else spurious++;
        if (i24 & 0x10) cw(0x18, 0x60);
        if (i24 & 0x20) cw(0x18, 0x50);
    } else spurious++;
    iw_eoi();
}

int main(int argc, char **argv) {
    unsigned irq; unsigned char t;
    if (argc < 2) { printf("usage: IWIRQ irq\n"); return 2; }
    irq = atoi(argv[1]);
    if (!iw_start()) return 2;
    /* 1C88C: the IRQ under test on channel 1; channel 2 and the other devices' IRQs off */
    irq1 = irq; irq2 = 0; irqsb = 0; irqext = 0; irqmpu = 0;
    iw_open();
        if (!iw_pick_irq()) { printf("UltraSound IRQ %u failed: no IRQ to hook\n", irq); return 1; }
    iw_hook(isr);
    /* the test: mode 3, clear I24 and CSR1R, IEN, timer 25000 x 10 us, TE */
    _disable();
    cw(0x0C, 0x6C);
    cw(0x18, 0); outp(pcodar + 2, 0);
    cw(0x0A, (unsigned char)(cr(0x0A) | 0x02));
    cw(0x15, 0x61); cw(0x14, 0xA8);
    outp(pcodar, (unsigned char)((inp(pcodar) & 0xE0) | 0x10)); t = (unsigned char)inp(pcodar + 1); outp(pcodar + 1, t | 0x40);
    _enable();
    { unsigned long t0 = *bios_tick; while (*bios_tick - t0 < 37 && !passflag) ; }
    _disable();
    outp(pcodar, (unsigned char)((inp(pcodar) & 0xE0) | 0x10)); t = (unsigned char)inp(pcodar + 1); outp(pcodar + 1, t & ~0x40);
    cw(0x0A, (unsigned char)(cr(0x0A) & ~0x02));
    _enable();
    iw_unhook();
    pnp_wfk();
    printf("UltraSound IRQ %u %s (%u timer interrupts counted, %u spurious)\n", irq, passflag ? "passed" : "failed", passflag * 4 + subcnt, spurious);
    return passflag ? 0 : 1;
}
