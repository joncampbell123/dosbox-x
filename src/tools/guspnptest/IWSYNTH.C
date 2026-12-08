/* IWSYNTH: InterWave enhanced mode synthesizer test (SGMI[0]): plays three looping square waves, one
 * after another, each from a different place, and records each to a WAV file through the DOSBox-X
 * integration device (port 28h, needs "integration device=true"):
 *   1. 8-bit from ROM (SMSI[7]) at 000100h, the ROM image must hold a square wave of period 64 bytes
 *      (+/-64) from 000000h to 00FFFFh
 *   2. 8-bit from DRAM with SUAI=1 and address 100000h (address bits 21-20): local memory 500000h, period 32
 *   3. 16-bit from DRAM at address 180000h: local memory 300000h (bits 22-0 doubled), period 16
 *   4. wave 1 again in offset mode (SMSI[5]) with LOFF 0 and ROFF FFFh: left only
 *   5. wave 1 with the tremolo LFO (SGMI[1], block at 0F0000h): 21.5Hz, full depth
 *   6. wave 1 with the vibrato LFO: about 2.7Hz, full depth (+/-12.4% of FC 1.0)
 *   7. effects: voice 1 plays wave 1 at output volume 0 into effects accumulator 0 (SEASI 01h, EVOL full),
 *      voice 8 (SMSI[0]) writes accumulator 0 to a 16-bit delay line at 0C0000h (local memory 180000h)
 *      and reads it 1000 frames behind: the wave comes out of voice 8 only, about 23ms late
 * SAVI is set to 32 voices first: in enhanced mode the frame rate must stay 44.1kHz regardless.
 * LMSBAI (51h, 16-bit local memory port) is checked first: words written to DRAM read back through LMBDR,
 * and a ROM word read through LMSBAI equals the two ROM bytes read through LMBDR.
 * SVIRI (9Fh) must read with bits 7-6 High (no voice interrupt pending).
 * Then the 10-bit frequency fraction: a voice at SFCI 0001h (1/1024 per frame) must move about 21 samples
 * in half a second in enhanced mode, and not at all in GUS mode (bit 0 held Low); printed as passed/failed.
 * The WAV files are checked on the host (see run.sh). Needs gusmemsize=8192. On a real card the waves
 * just play (2 and 3 need 8MB of DRAM) and nothing is recorded. */
#include "IWLIB.H"

static void voice(unsigned v) { outp(p3xr + 2, v); }
static unsigned gf1_r16(unsigned char r) { outp(p3xr + 3, r); return inpw(p3xr + 4); }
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
/* LFO parameter block (1KB, all 64 LFOs) at 0F0000h: voice 0's lfo 0 tremolo or 1 vibrato as given,
 * every other LFO disabled */
static void lfo_setup(int vib, unsigned ctrl, unsigned char dfinal) {
    unsigned i, j;
    gf1_w8(0x53, 0x01);
    gf1_w16(0x43, 0x0000); gf1_w8(0x44, 0x0F);
    for (i = 0; i < 1024; i++) outp(p3xr + 7, 0);
    gf1_w16(0x43, 0x0000); gf1_w8(0x44, 0x0F);
    for (j = 0; j < 2; j++) {
        unsigned c = ((int)j == vib) ? ctrl : 0;
        unsigned char blk[16];
        for (i = 0; i < 16; i++) blk[i] = 0;
        blk[0] = (unsigned char)c; blk[1] = (unsigned char)(c >> 8);
        blk[2] = dfinal; blk[3] = 0;                          /* DEPTHFINAL, DEPTHINC 0: no ramp */
        blk[10] = (unsigned char)(dfinal * 32u); blk[11] = (unsigned char)((dfinal * 32u) >> 8);   /* DEPTH[0] */
        for (i = 0; i < 16; i++) outp(p3xr + 7, blk[i]);
    }
    gf1_w8(0x53, 0x00);
    gf1_w16(0x1A, 0x03C0);                    /* SLFOBI: 0F0000h >> 10 */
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
    if (smsi & 0x20) {                        /* offset mode: left full, right off */
        gf1_w16(0x13, 0x0000); gf1_w16(0x1C, 0x0000);
        gf1_w16(0x0C, 0xFFF0); gf1_w16(0x1B, 0xFFF0);
    }
    printf("%s: SUAI %02X SMSI %02X ", what, gf1_r8(0x90), gf1_r8(0x95));
    ig_capture();
    gf1_w8(0x00, ctl);                        /* loop, run */
    delay_ticks(9);
    { unsigned hi; outp(p3xr + 3, 0x8A); hi = inpw(p3xr + 4); printf("current address bits 21-7 %04X\n", hi); }
    ig_capture();
    gf1_w8(0x00, 0x03);
}
static void fx_play(void) {
    unsigned i;
    gf1_w8(0x53, 0x01);                       /* clear the delay line: 4096 16-bit samples at 180000h */
    gf1_w16(0x43, 0x0000); gf1_w8(0x44, 0x18);
    for (i = 0; i < 8192; i++) outp(p3xr + 7, 0);
    gf1_w8(0x53, 0x00);
    voice(0); gf1_w8(0x15, 0x02);             /* voice 0 off: a stopped voice still outputs its sample */
    voice(1);                                 /* signal voice: silent itself, full effects volume */
    gf1_w8(0x00, 0x03);
    gf1_w8(0x10, 0); gf1_w8(0x15, 0x80);
    vaddr(0x02, 0x000100UL); vaddr(0x04, 0x000100UL + 64 * 64); vaddr(0x0A, 0x000100UL);
    gf1_w16(0x01, 0x0400);
    gf1_w8(0x0D, 0x03); gf1_w16(0x09, 0x0000);
    gf1_w8(0x14, 0x01);                       /* SEASI: effects accumulator 0 */
    gf1_w16(0x16, 0xFFF0); gf1_w16(0x1D, 0xFFF0);
    printf("effects: voice 1 SEASI %02X SEVI %04X, ", gf1_r8(0x94), gf1_r16(0x96));
    voice(8);                                 /* effects processor for accumulator 0 */
    gf1_w8(0x00, 0x03);
    gf1_w8(0x10, 0); gf1_w8(0x15, 0x01);
    vaddr(0x02, 0x0C0000UL); vaddr(0x04, 0x0C0000UL + 4096); vaddr(0x0A, 0x0C0000UL);
    vaddr(0x11, 0x0C0000UL + 1000);           /* write address: 1000 frames ahead of the read address */
    gf1_w16(0x01, 0x0400);
    gf1_w8(0x0C, 7);
    gf1_w8(0x0D, 0x07);                       /* SVCI: stopped, PCM operation */
    gf1_w16(0x09, 0xE000);
    printf("voice 8 SMSI %02X SEA %04X:%04X ", gf1_r8(0x95), gf1_r16(0x91), gf1_r16(0x92));
    ig_capture();
    voice(1); gf1_w8(0x00, 0x08);
    voice(8); gf1_w8(0x00, 0x0C);
    delay_ticks(9);
    voice(8); { unsigned hi = gf1_r16(0x91); printf("-> %04X\n", hi); }
    ig_capture();
    voice(8); gf1_w8(0x00, 0x03); gf1_w8(0x15, 0x02);
    voice(1); gf1_w8(0x00, 0x03); gf1_w8(0x14, 0x00); gf1_w16(0x16, 0); gf1_w16(0x1D, 0); gf1_w8(0x15, 0x02);
}

/* LMSBAI: 16-bit access at the LMC I/O address (bit 0 Low), +2 with auto-increment */
static int lmsbai_check(void) {
    unsigned w0, w1, b0, b1, b2, b3, rw;
    gf1_w8(0x53, 0x01);                       /* DRAM, auto-increment */
    gf1_w16(0x43, 0x0001); gf1_w8(0x44, 0x0E); /* 0E0001h: bit 0 is ignored */
    gf1_w16(0x51, 0x1234); gf1_w16(0x51, 0x5678);
    gf1_w16(0x43, 0x0000); gf1_w8(0x44, 0x0E);
    b0 = inp(p3xr + 7); b1 = inp(p3xr + 7); b2 = inp(p3xr + 7); b3 = inp(p3xr + 7);
    gf1_w16(0x43, 0x0000); gf1_w8(0x44, 0x0E);
    w0 = gf1_r16(0x51); w1 = gf1_r16(0x51);
    gf1_w8(0x53, 0x03);                       /* ROM, auto-increment */
    gf1_w16(0x43, 0x0100); gf1_w8(0x44, 0x00);
    rw = gf1_r16(0x51);
    gf1_w16(0x43, 0x0100); gf1_w8(0x44, 0x00);
    { unsigned r0 = inp(p3xr + 7), r1 = inp(p3xr + 7);
    gf1_w8(0x53, 0x00);
    printf("LMSBAI: DRAM bytes %02X %02X %02X %02X, words %04X %04X, ROM word %04X (bytes %02X %02X)\n", b0, b1, b2, b3, w0, w1, rw, r0, r1);
    return b0 == 0x34 && b1 == 0x12 && b2 == 0x78 && b3 == 0x56 && w0 == 0x1234 && w1 == 0x5678 && rw == (r0 | (r1 << 8)); }
}

/* voice 1 at SFCI 0001h from address 0 for half a second: returns the integer samples moved */
static unsigned frac_moved(void) {
    unsigned hi, lo;
    voice(1);
    gf1_w8(0x00, 0x03);
    gf1_w8(0x15, 0x00);
    gf1_w8(0x17, 0x00); gf1_w8(0x18, 0x00);   /* no LFO values left over */
    vaddr(0x02, 0); vaddr(0x04, 0x3FFFF0UL); vaddr(0x0A, 0);
    gf1_w16(0x01, 0x0001);
    gf1_w16(0x09, 0);
    gf1_w8(0x00, 0x00);
    delay_ticks(9);
    gf1_w8(0x00, 0x03);
    outp(p3xr + 3, 0x8A); hi = inpw(p3xr + 4);
    outp(p3xr + 3, 0x8B); lo = inpw(p3xr + 4);
    return (hi << 7) | (lo >> 9);
}
int main(void) {
    unsigned v, moved;
    int fail = 0;
    if (!iw_start()) return 2;
    pnp_wfk();
    gf1_w8(0x4C, 0x01);                       /* out of reset (this clears bits 2-1) */
    gf1_w8(0x4C, 0x07);                       /* then DAC on, IRQs on */
    moved = frac_moved();
    printf("SFCI 0001h in GUS mode: moved %u samples (want 0)\n", moved);
    if (moved != 0) fail = 1;
    gf1_w8(0x0E, 0xDF);                       /* SAVI: 32 voices (19.4kHz in GUS mode) */
    gf1_w8(0x19, 0x01);                       /* SGMI: enhanced mode */
    printf("SGMI %02X\n", gf1_r8(0x99));
    if (!lmsbai_check()) { printf("LMSBAI check failed\n"); fail = 1; }
    v = gf1_r8(0x9F);                         /* SVIRI: no voice interrupt pending, nothing cleared */
    printf("SVIRI %02X\n", v);
    if ((v & 0xC0) != 0xC0) { printf("SVIRI check failed\n"); fail = 1; }
    for (v = 0; v < 32; v++) { voice(v); gf1_w8(0x00, 0x03); gf1_w8(0x15, 0x02); gf1_w16(0x09, 0); }
    outp(p2xr, 0x09);                         /* line out on, line in off, latches */
    fill(0x500000UL, 32, 0, 0x1000);
    fill(0x300000UL, 16, 1, 0x800);
    play("ROM 8-bit", 0, 0x80, 0x000100UL, 0x000100UL + 64 * 64, 0);
    play("DRAM 8-bit SUAI 1", 1, 0x00, 0x100000UL, 0x100000UL + 32 * 64, 0);
    play("DRAM 16-bit", 0, 0x00, 0x180000UL, 0x180000UL + 16 * 64, 1);
    play("ROM 8-bit offsets L 000 R FFF", 0, 0xA0, 0x000100UL, 0x000100UL + 64 * 64, 0);
    gf1_w8(0x19, 0x03);                       /* SGMI: enhanced mode + LFOs */
    lfo_setup(0, 0x8000 | 0x7FF, 0xFF);       /* tremolo, 21.5Hz */
    play("ROM 8-bit tremolo", 0, 0x80, 0x000100UL, 0x000100UL + 64 * 64, 0);
    printf("SVLFOI now %02X\n", gf1_r8(0x98));
    lfo_setup(1, 0x8000 | 0x100, 0xFF);       /* vibrato, 2.7Hz */
    play("ROM 8-bit vibrato", 0, 0x80, 0x000100UL, 0x000100UL + 64 * 64, 0);
    printf("SFLFOI now %02X\n", gf1_r8(0x97));
    lfo_setup(-1, 0, 0);
    gf1_w8(0x19, 0x01);
    fx_play();
    moved = frac_moved();
    printf("SFCI 0001h in enhanced mode: moved %u samples (want about 21)\n", moved);
    if (moved < 15 || moved > 30) fail = 1;
    for (v = 0; v < 32; v++) { voice(v); gf1_w8(0x15, 0x02); }
    gf1_w8(0x19, 0x00);
    printf("SGMI %02X after\n", gf1_r8(0x99));
    printf(fail ? "IWSYNTH fraction and LMSBAI tests failed\n" : "IWSYNTH fraction and LMSBAI tests passed\n");
    return fail;
}
