/* SETUP's 58F5:06F2: read back UICI/UDCI; hook the IRQ the card's interrupts arrive on */
static unsigned hirq;
static void (__interrupt __far *oldvec)(void);
static unsigned char m21, mA1;
static unsigned hookvec;
static unsigned iw_pick_irq(void) {
    unsigned char uici, udci;
    _disable();
    gf1_w8(0x5B, (unsigned char)(gf1_r8(0x5B) | 0x09));
    outp(p2xr, inp(p2xr) | 0x40);
    outp(p2xr + 0xF, inp(p2xr + 0xF) & 0xF8);
    uici = (unsigned char)inp(p2xr + 0xB);
    outp(p2xr, inp(p2xr) & 0xBF);
    udci = (unsigned char)inp(p2xr + 0xB);
    gf1_w8(0x5B, (unsigned char)(gf1_r8(0x5B) & 0xF6));
    _enable();
    hirq = irq1;
    if ((uici & 0x40) && (udci & 0x80)) hirq = irq2;
    printf("UICI %02Xh UDCI %02Xh -> hooks IRQ %u\n", uici, udci, hirq);
    return hirq;
}
static void iw_hook(void (__interrupt __far *isr)(void)) {
    hookvec = hirq < 8 ? 8 + hirq : 0x70 + hirq - 8;
    oldvec = _dos_getvect(hookvec); _dos_setvect(hookvec, isr);
    m21 = (unsigned char)inp(0x21); mA1 = (unsigned char)inp(0xA1);
    if (hirq < 8) outp(0x21, m21 & ~(1 << hirq)); else { outp(0xA1, mA1 & ~(1 << (hirq - 8))); outp(0x21, m21 & ~4); }
}
static void iw_unhook(void) { outp(0x21, m21); outp(0xA1, mA1); _dos_setvect(hookvec, oldvec); }
static void iw_eoi(void) { if (hirq >= 8) outp(0xA0, 0x20); outp(0x20, 0x20); }
/* 5AA38: GF1 sources first */
static void iw_isr_gf1(void) {
    unsigned char s, guard = 0;
    while ((s = inp(p2xr + 6)) != 0 && ++guard < 16) {
        if (s & 0x60) (void)gf1_r8(0x8F);
        if (s & 0x0C) { unsigned char t = gf1_r8(0x45); gf1_w8(0x45, (unsigned char)(t & ~0x0C)); gf1_w8(0x45, t); }
        if (s & 0x80) (void)gf1_r8(0x41);
    }
}
