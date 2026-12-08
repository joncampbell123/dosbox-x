/* SETUP.EXE's GUS memory test (1D4EE): enhanced mode (SGMI[0]), LMCFI 53h[1:0] = 0, count the 4 MB banks
   (LMCI 52h = xxxCh), size each in 16 KB steps, then write and read back AAh at every byte.
   IWMEM [quick]      exit code 0 = passed */
#include "IWLIB.H"

static unsigned gf1_r16(unsigned char r) { outp(p3xr + 3, r); return inpw(p3xr + 4); }
static void poke_b(unsigned bank, unsigned long a, unsigned char v) {
    gf1_w16(0x43, (unsigned)a); gf1_w8(0x44, (unsigned char)((bank << 6) | ((a >> 16) & 0x3F))); outp(p3xr + 7, v);
}
static unsigned char peek_b(unsigned bank, unsigned long a) {
    gf1_w16(0x43, (unsigned)a); gf1_w8(0x44, (unsigned char)((bank << 6) | ((a >> 16) & 0x3F))); return (unsigned char)inp(p3xr + 7);
}
static unsigned count_banks(void) {           /* 1D208 */
    unsigned lmci = gf1_r16(0x52), b, n = 0;
    gf1_w16(0x52, (lmci & 0xFFF0) | 0x0C);
    for (b = 0; b < 4; b++) {
        poke_b(b, 0, 0xAA); poke_b(b, 1, 0x00);   /* 44h keeps the bank; only 43h changes */
        if (peek_b(b, 0) == 0xAA) n++;
    }
    gf1_w16(0x52, lmci);
    return n;
}
int main(int argc, char **argv) {
    unsigned banks, b, lmci; unsigned long total = 0, a, step = 0x4000UL, top = 0x400000UL;
    int quick = argc > 1;
    if (!iw_start()) return 2;
    iw_open();
    /* 1D1AD */
    { unsigned char s = gf1_r8(0x99); gf1_w8(0x19, (unsigned char)(s | 1)); }
    { unsigned char l = gf1_r8(0x53); outp(p3xr + 5, l & 0xFC); }
    banks = count_banks();
    lmci = gf1_r16(0x52); gf1_w16(0x52, (lmci & 0xFFF0) | 0x0C);
    for (b = 0; b < banks; b++) {
        for (a = step; a - 1 < top; a += step) poke_b(b, a - 1, (unsigned char)((a - 1 == top - 1) ? 0xAA : 0x00));
        for (a = step; a - 1 < top; a += step) if (peek_b(b, a - 1) == 0xAA) { total += a; break; }
    }
    gf1_w16(0x52, lmci);
    printf("SGMI %02Xh LMCI %04Xh: %u bank(s), %lu KB\n", gf1_r8(0x99), lmci, banks, total >> 10);
    if (total == 0) { printf("GUS memory test failed: no memory\n"); return 1; }
    for (a = 0; a < total; a++) {
        if (quick && (a & 0xFFF) != 0) continue;
        gf1_w16(0x43, (unsigned)a); gf1_w8(0x44, (unsigned char)(a >> 16)); outp(p3xr + 7, 0xAA);
        if (inp(p3xr + 7) != 0xAA) { printf("GUS memory test failed at %lXh\n", a); gf1_w8(0x19, (unsigned char)(gf1_r8(0x99) & ~1)); return 1; }
    }
    gf1_w8(0x19, (unsigned char)(gf1_r8(0x99) & ~1));
    pnp_wfk();
    printf("GUS memory test passed (%lu KB)\n", total >> 10);
    return 0;
}
