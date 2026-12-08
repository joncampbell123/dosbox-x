/* IWSYNTH: InterWave enhanced mode synthesizer test (SGMI[0]): plays three looping square waves, one
 * after another, each from a different place, and records each to a WAV file through the DOSBox-X
 * integration device (port 28h, needs "integration device=true"):
 *   1. 8-bit from ROM (SMSI[7]) at 000100h, the ROM image must hold a square wave of period 64 bytes
 *      (+/-64) from 000000h to 00FFFFh
 *   2. 8-bit from DRAM with SUAI=1 and address 100000h (address bits 21-20): local memory 500000h, period 32
 *   3. 16-bit from DRAM at address 180000h: local memory 300000h (bits 22-0 doubled), period 16
 * The WAV files are checked on the host (see run.sh). Needs gusmemsize=8192. On a real card the waves
 * just play (2 and 3 need 8MB of DRAM) and nothing is recorded. */
#include "IWLIB.H"

static void voice(unsigned v) { outp(p3xr + 2, v); }
static void vaddr(unsigned char reghi, unsigned long a) {   /* integer address a into the register pair reghi/reghi+1 */
    gf1_w16(reghi, (unsigned)((a >> 7) & 0x7FFF));
    gf1_w16((unsigned char)(reghi + 1), (unsigned)((a & 0x7F) << 9));
}
static void fill(unsigned long rla, unsigned period, int is16, unsigned long count) {
    unsigned long i;
    gf1_w8(0x53, 0x01);                       /* LMCI: DRAM, auto-increment */
    gf1_w16(0x43, (unsigned)rla); gf1_w8(0x44, (unsigned char)(rla >> 16));
    for (i = 0; i < count; i++) {
        int s = ((i % period) < period / 2) ? 64 : -64;
        if (is16) { outp(p3xr + 7, 0); outp(p3xr + 7, (unsigned char)s); }
        else outp(p3xr + 7, (unsigned char)s);
    }
    gf1_w8(0x53, 0x00);
}
static void ig_capture(void) {             /* toggle WAV capture: register C54010h, bit 2 */
    outp(0x2A, 0x00);                         /* reset latch */
    outp(0x28, 0x10); outp(0x28, 0x40); outp(0x28, 0xC5); outp(0x28, 0x00);
    outp(0x29, 0x04); outp(0x29, 0); outp(0x29, 0); outp(0x29, 0);
}
static void play(const char *what, unsigned char suai, unsigned char smsi, unsigned long start, unsigned long end, int is16) {
    unsigned char ctl = (unsigned char)(0x08 | (is16 ? 0x04 : 0));
    voice(0);
    gf1_w8(0x00, 0x03);                       /* stop */
    gf1_w8(0x10, suai);                       /* SUAI */
    gf1_w8(0x15, smsi);                       /* SMSI */
    vaddr(0x02, start); vaddr(0x04, end); vaddr(0x0A, start);
    gf1_w16(0x01, 0x0400);                    /* 1.0 */
    gf1_w8(0x0C, 7);
    gf1_w8(0x0D, 0x03);
    gf1_w16(0x09, 0xE000);
    printf("%s: SUAI %02X SMSI %02X ", what, gf1_r8(0x90), gf1_r8(0x95));
    ig_capture();
    gf1_w8(0x00, ctl);                        /* loop, run */
    delay_ticks(9);
    { unsigned hi; outp(p3xr + 3, 0x8A); hi = inpw(p3xr + 4); printf("current address bits 21-7 %04X\n", hi); }
    ig_capture();
    gf1_w8(0x00, 0x03);
}
int main(void) {
    unsigned v;
    if (!iw_start()) return 2;
    pnp_wfk();
    gf1_w8(0x4C, 0x01);                       /* out of reset (this clears bits 2-1) */
    gf1_w8(0x4C, 0x07);                       /* then DAC on, IRQs on */
    gf1_w8(0x19, 0x01);                       /* SGMI: enhanced mode */
    printf("SGMI %02X\n", gf1_r8(0x99));
    for (v = 0; v < 32; v++) { voice(v); gf1_w8(0x00, 0x03); gf1_w8(0x15, 0x02); gf1_w16(0x09, 0); }
    outp(p2xr, 0x09);                         /* line out on, line in off, latches */
    fill(0x500000UL, 32, 0, 0x1000);
    fill(0x300000UL, 16, 1, 0x800);
    play("ROM 8-bit", 0, 0x80, 0x000100UL, 0x000100UL + 64 * 64, 0);
    play("DRAM 8-bit SUAI 1", 1, 0x00, 0x100000UL, 0x100000UL + 32 * 64, 0);
    play("DRAM 16-bit", 0, 0x00, 0x180000UL, 0x180000UL + 16 * 64, 1);
    for (v = 0; v < 32; v++) { voice(v); gf1_w8(0x15, 0x02); }
    gf1_w8(0x19, 0x00);
    printf("SGMI %02X after\n", gf1_r8(0x99));
    return 0;
}
