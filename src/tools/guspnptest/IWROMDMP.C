/* IWROMDMP: dump the ROM of a Gravis UltraSound PnP (AMD InterWave) card to files.
 *
 *   IWROMDMP [full] [p3xr hex]
 *
 * The card is found through PnP (vendor GRV0001) and must already be configured (IWINIT or the PnP BIOS).
 * Programmer's Guide chapter 15: in enhanced mode (SGMI[0]) the LMC Control register LMCI (53h) bit 1
 * switches I/O memory cycles from DRAM to ROM; the address goes in LMALI/LMAHI (43h/44h) and the bytes are
 * read at LMBDR (P3XR+7). There are up to four ROM banks, each a 4 MB window (address bits 23-22). LMCFI
 * (52h) bits 7-5 give the bank size: 0 = 128Kx16 (256 KB), 1 = 512 KB, 2 = 1 MB, 3 = 2 MB, 4 = 4 MB.
 *
 * Writes IWROM0.BIN .. IWROM3.BIN, one per bank, of the configured bank size (or the whole 4 MB window
 * with "full"), skips banks that read as one repeated byte (no ROM there), and reports whether the
 * second half of a bank mirrors the first (the bank is smaller than configured). Registers are restored.
 * Exit code 0 = at least one bank written, 1 = nothing found, 2 = card not found or not configured. */
#include "IWLIB.H"
#include <string.h>
#include <stdlib.h>

#define CHUNK 4096u
static unsigned char buf[CHUNK];

static unsigned gf1_r16(unsigned char r) { outp(p3xr + 3, r); return inpw(p3xr + 4); }

/* read len bytes of ROM at a: address loaded per chunk, auto-increment inside it, interrupts off so that
 * a TSR's interrupt handler cannot move the GF1 index or address under us */
static void rom_read(unsigned long a, unsigned char *d, unsigned len) {
    unsigned i;
    _disable();
    gf1_w16(0x43, (unsigned)a);
    gf1_w8(0x44, (unsigned char)(a >> 16));
    for (i = 0; i < len; i++) d[i] = (unsigned char)inp(p3xr + 7);
    _enable();
}

static void hexdump(unsigned long a, const unsigned char *d, unsigned len) {
    unsigned i, j;
    for (i = 0; i < len; i += 16) {
        printf("  %06lX ", a + i);
        for (j = 0; j < 16; j++) printf(" %02X", d[i + j]);
        printf("  ");
        for (j = 0; j < 16; j++) putchar(d[i + j] >= 32 && d[i + j] < 127 ? d[i + j] : '.');
        printf("\n");
    }
}

int main(int argc, char **argv) {
    static const char *sizes[8] = { "128Kx16", "256Kx16", "512Kx16", "1Mx16", "2Mx16", "reserved", "reserved", "reserved" };
    unsigned long banksize, a, mirror_ok;
    unsigned lmcfi, i, b, written = 0, full = 0, rcfg;
    unsigned char sgmi, lmci;
    unsigned p3_override = 0;

    for (i = 1; i < (unsigned)argc; i++) {
        if (!stricmp(argv[i], "full")) full = 1;
        else p3_override = (unsigned)strtoul(argv[i], NULL, 16);
    }
    if (p3_override) p3xr = p3_override;
    else {
        if (!iw_start()) return 2;
        pnp_wfk();
    }
    if (p3xr == 0) { printf("the card has no P3XR address: run IWINIT first\n"); return 2; }

    sgmi = gf1_r8(0x99);
    lmcfi = gf1_r16(0x52);
    lmci = gf1_r8(0x53);
    rcfg = (lmcfi >> 5) & 7;
    printf("P3XR %Xh: SGMI %02Xh LMCFI %04Xh (ROM banks %s) LMCI %02Xh\n", p3xr, sgmi, lmcfi, sizes[rcfg], lmci);
    if (rcfg > 4 && !full) { printf("ROM configuration is reserved; use IWROMDMP full\n"); return 1; }
    banksize = full ? 0x400000UL : (0x40000UL << rcfg);

    gf1_w8(0x19, (unsigned char)(sgmi | 0x01));                  /* enhanced mode */
    gf1_w8(0x53, (unsigned char)((lmci & ~0x0C) | 0x03));        /* ROM, auto-increment, no MSB inversion */

    for (b = 0; b < 4; b++) {
        char name[16];
        FILE *f;
        unsigned long base = (unsigned long)b << 22;
        unsigned char first, same = 1;

        rom_read(base, buf, 256);
        first = buf[0];
        for (i = 0; i < 256; i++) if (buf[i] != first) same = 0;
        printf("bank %u (%06lXh):\n", b, base);
        hexdump(base, buf, 64);
        if (same) {
            /* look further in before calling it empty */
            for (a = 0; a < banksize && same; a += 0x10000UL) {
                rom_read(base + a, buf, 256);
                for (i = 0; i < 256; i++) if (buf[i] != first) { same = 0; break; }
            }
        }
        if (same) { printf("  reads %02Xh throughout: no ROM, skipped\n", first); continue; }

        sprintf(name, "IWROM%u.BIN", b);
        f = fopen(name, "wb");
        if (f == NULL) { printf("  cannot create %s\n", name); break; }
        for (a = 0; a < banksize; a += CHUNK) {
            rom_read(base + a, buf, CHUNK);
            if (fwrite(buf, 1, CHUNK, f) != CHUNK) { printf("  write error (disk full?)\n"); break; }
            if ((a & 0x3FFFFUL) == 0) { printf("\r  %s: %lu KB", name, a >> 10); fflush(stdout); }
        }
        fclose(f);
        printf("\r  %s: %lu KB written\n", name, a >> 10);
        written++;

        /* does the upper half repeat the lower half? then the ROM is smaller than the window dumped */
        mirror_ok = 1;
        for (a = 0; a < banksize / 2 && mirror_ok; a += 0x8000UL) {
            static unsigned char lo[256];
            rom_read(base + a, lo, 256);
            rom_read(base + banksize / 2 + a, buf, 256);
            if (memcmp(lo, buf, 256)) mirror_ok = 0;
        }
        if (mirror_ok) printf("  note: the upper %lu KB repeat the lower half (ROM smaller than the dump)\n", banksize >> 11);
    }

    gf1_w8(0x53, lmci);
    gf1_w16(0x52, lmcfi);
    gf1_w8(0x19, sgmi);
    printf(written ? "%u bank(s) dumped\n" : "no ROM found\n", written);
    return written ? 0 : 1;
}
