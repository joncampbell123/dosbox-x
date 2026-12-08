/* SETUP.EXE's Play DMA and Record DMA test (1CC27, the same for both): 16 bytes of codec playback,
   8 kHz u-law mono, by DMA on the channel under test; passes on the playback interrupt.
   IWDMA channel      exit code 0 = passed */
#include "IWLIB.H"
#include "IWHOOK.H"

static volatile unsigned pints, other;
static void __interrupt __far isr(void) {
    unsigned char i24;
    iw_isr_gf1();
    if (inp(pcodar + 2) & 1) {
        i24 = (unsigned char)(cr(0x18) & 0x70);
        if (i24 & 0x10) { pints++; cw(0x18, 0x60); }
        if (i24 & 0x20) cw(0x18, 0x50);
        if (i24 & 0x40) cw(0x18, 0x30);
        if (!(i24 & 0x10)) other++;
    } else other++;
    iw_eoi();
}

static const unsigned char pagep[8] = { 0x87, 0x83, 0x81, 0x82, 0x8F, 0x8B, 0x89, 0x8A };
static void dma_prog(unsigned ch, unsigned long phys, unsigned len, unsigned char mode) {
    unsigned c = ch & 3;
    if (ch < 4) {
        unsigned cnt = len - 1;
        outp(0x0A, c | 4); outp(0x0C, 0); outp(c * 2, (unsigned char)phys); outp(c * 2, (unsigned char)(phys >> 8));
        outp(pagep[ch], (unsigned char)(phys >> 16)); outp(0x0B, mode | c); outp(0x0C, 0);
        outp(c * 2 + 1, (unsigned char)cnt); outp(c * 2 + 1, (unsigned char)(cnt >> 8)); outp(0x0A, c);
    } else {
        unsigned long w = phys >> 1; unsigned cnt = len / 2 - 1;
        outp(0xD4, c | 4); outp(0xD8, 0); outp(0xC0 + c * 4, (unsigned char)w); outp(0xC0 + c * 4, (unsigned char)(w >> 8));
        outp(pagep[ch], (unsigned char)(phys >> 16)); outp(0xD6, mode | c); outp(0xD8, 0);
        outp(0xC2 + c * 4, (unsigned char)cnt); outp(0xC2 + c * 4, (unsigned char)(cnt >> 8)); outp(0xD4, c);
    }
}
static void dma_mask(unsigned ch) { if (ch < 4) outp(0x0A, (ch & 3) | 4); else outp(0xD4, (ch & 3) | 4); }

int main(int argc, char **argv) {
    unsigned ch; static unsigned char buf[64]; unsigned char far *b; unsigned long phys; unsigned long t0;
    if (argc < 2) { printf("usage: IWDMA channel\n"); return 2; }
    ch = atoi(argv[1]);
    if (ch > 7 || ch == 4) { printf("bad DMA channel\n"); return 2; }
    if (!iw_start()) return 2;
    /* 1CC27: the 8237 first, 16 bytes from address 0 (with SETUP's read of GF1 41h at a fixed 343h/345h) */
    outp(0x343, 0x41); (void)inp(0x345); outp(0x345, 0); outp(0x343, 0x41); (void)inp(0x345);
    dma_prog(ch, 0, 16, 0x48);
    dma_mask(ch);
    /* the GUS IRQ on both IRQ channels, the channel under test as both DMA channels */
    irq2 = irq1; irqsb = 0; irqext = 0; irqmpu = 0; dmaext = 4; dma1 = ch; dma2 = ch;
    iw_open();
    pnp_ldn(0); pnp_w(0x30, 1);
    if (!iw_pick_irq()) { printf("Playback DMA %u failed: no IRQ\n", ch); return 1; }
    iw_hook(isr);
    /* codec: DMA (not PIO) playback, mode 2, IEN, 8 kHz u-law mono, count 16 */
    _disable();
    cw(0x49, (unsigned char)(cr(0x49) & 0x3F)); outp(pcodar, 0x09);
    cw(0x0C, 0x40);
    cw(0x18, 0); outp(pcodar + 2, 0);
    cw(0x0A, (unsigned char)(cr(0x0A) | 0x02));
    cw(0x48, 0x20); outp(pcodar, 0x08);
    cw(0x0F, 0x0F); cw(0x0E, 0x00);
    _enable();
    /* buffer: 16 bytes of u-law silence inside one 64 KB page */
    b = (unsigned char far *)buf; phys = ((unsigned long)FP_SEG(b) << 4) + FP_OFF(b);
    if ((phys & 0xFFFF) > 0xFFC0) phys += 0x40;
    { unsigned i; for (i = 0; i < sizeof(buf); i++) buf[i] = 0xFF; }
    phys = (phys + 15) & ~15UL;
    dma_prog(ch, phys, 16, 0x48);
    _disable(); outp(pcodar, (unsigned char)((inp(pcodar) & 0xE0) | 0x09)); outp(pcodar + 1, inp(pcodar + 1) | 1); _enable();
    t0 = *bios_tick; while (*bios_tick - t0 < 37 && !pints) ;
    _disable(); cw(0x09, (unsigned char)(cr(0x09) & ~1)); cw(0x0A, (unsigned char)(cr(0x0A) & ~2)); _enable();
    dma_mask(ch);
    iw_unhook();
    cw(0x0C, 0x6C);
    pnp_wfk();
    printf("Playback/Record DMA %u %s (%u playback interrupts, %u other)\n", ch, pints ? "passed" : "failed", pints, other);
    return pints ? 0 : 1;
}
