/* Shared pieces of the GUS PnP SETUP.EXE (1997) hardware tests, recreated from its InterWave SDK code */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <conio.h>
#include <dos.h>

static unsigned rdp;                      /* PnP read data port, found by probing like SETUP (203h, 207h, 20Bh, ...) */
static unsigned csn;
static unsigned p2xr, p3xr, pcodar, pext, pgame, psb, pmpu;
static unsigned irq1, irq2, dma1, dma2, irqext, irqsb, irqmpu, dmaext;

static void pnp_w(unsigned char r, unsigned char v) { outp(0x279, r); outp(0xA79, v); }
static unsigned char pnp_r(unsigned char r) { outp(0x279, r); return inp(rdp); }
static void pnp_key(void) {
    unsigned char l = 0x6A; int i;
    outp(0x279, 0); outp(0x279, 0); outp(0x279, l);
    for (i = 1; i < 32; i++) { l = (unsigned char)((l >> 1) | ((((l >> 1) ^ l) & 1) << 7)); outp(0x279, l); }
}
static void pnp_wake(unsigned c) { pnp_w(3, (unsigned char)c); }
static void pnp_ldn(unsigned l) { pnp_w(7, (unsigned char)l); }
static void pnp_wfk(void) { pnp_w(2, 2); }
static unsigned char pnp_res_byte(void) { while (!(pnp_r(5) & 1)) ; return pnp_r(4); }

static unsigned long far *bios_tick = (unsigned long far *)MK_FP(0x40, 0x6C);
static void delay_ticks(unsigned t) { unsigned long t0 = *bios_tick; while (*bios_tick - t0 < t) ; }
/* the SDK's delay: PIT channel 2 one-shot, n * 1193 counts (about n ms) */
static void iw_delay(unsigned n) {
    unsigned cnt = n * 0x4A9u, last = cnt, cur; unsigned char p61 = (unsigned char)(inp(0x61) & 0xFC);
    outp(0x61, p61); outp(0x43, 0xB0); outp(0x42, cnt & 0xFF); outp(0x42, cnt >> 8); outp(0x61, p61 | 1);
    do { outp(0x43, 0x80); cur = inp(0x42); cur |= (unsigned)inp(0x42) << 8; if (cur > last) break; last = cur; } while (cur <= cnt);
    outp(0x61, p61);
}

/* find the card: the SDK walks CSNs, reads 4 serial-identifier bytes, matches vendor GRV0001 (1E 56 00 01) */
static int iw_find(void) {
    static const unsigned ports[] = { 0x203, 0x207, 0x20B, 0x20F, 0x213, 0x217, 0x21B, 0x21F, 0x3E3, 0x3E7, 0x3EB, 0x3EF, 0x3F3, 0x3F7, 0x3FB, 0x3FF };
    unsigned i, c; unsigned char id[4];
    for (i = 0; i < sizeof(ports) / sizeof(ports[0]); i++) {
        rdp = ports[i];
        pnp_key();
        for (c = 1; c <= 10; c++) {
            unsigned j;
            pnp_wake(c);
            if (inp(rdp) == 0xFF && pnp_r(5) == 0xFF) continue;
            for (j = 0; j < 4; j++) id[j] = pnp_res_byte();
            if (id[0] == 0x1E && id[1] == 0x56 && id[2] == 0x00 && (id[3] & 0xF0) == 0x00) { csn = c; pnp_wfk(); return 1; }
        }
        pnp_wfk();
    }
    return 0;
}

static unsigned rd16(unsigned char r) { unsigned v = (unsigned)pnp_r(r) << 8; return v | pnp_r((unsigned char)(r + 1)); }
/* SETUP's 58F5:0E78: the current configuration of all five logical devices (card in config state) */
static void iw_read_config(void) {
    pnp_ldn(0); p2xr = rd16(0x60); p3xr = rd16(0x62); pcodar = rd16(0x64);
    irq1 = pnp_r(0x70) & 15; irq2 = pnp_r(0x72) & 15; dma1 = pnp_r(0x74) & 7; dma2 = pnp_r(0x75) & 7;
    pnp_ldn(1); pext = rd16(0x60); irqext = pnp_r(0x70) & 15; dmaext = pnp_r(0x74) & 7;
    pnp_ldn(4); pmpu = rd16(0x60); irqmpu = pnp_r(0x70) & 15;
    pnp_ldn(2); pgame = rd16(0x60);
    pnp_ldn(3); psb = rd16(0x60); irqsb = pnp_r(0x70) & 15;
}
static void wr16(unsigned char r, unsigned v) { pnp_w(r, (unsigned char)(v >> 8)); pnp_w((unsigned char)(r + 1), (unsigned char)v); }
/* SETUP's 58F5:1182: write it back */
static void iw_write_config(void) {
    pnp_ldn(0); wr16(0x60, p2xr); wr16(0x62, p3xr); wr16(0x64, pcodar);
    pnp_w(0x70, (unsigned char)(irq1 & 15)); pnp_w(0x72, (unsigned char)(irq2 & 15)); pnp_w(0x74, (unsigned char)(dma1 & 7)); pnp_w(0x75, (unsigned char)(dma2 & 7));
    pnp_ldn(1); wr16(0x60, pext); wr16(0x62, 0); pnp_w(0x70, (unsigned char)(irqext & 15)); pnp_w(0x74, (unsigned char)(dmaext & 7));
    pnp_ldn(2); wr16(0x60, pgame);
    pnp_ldn(3); wr16(0x60, psb); pnp_w(0x70, (unsigned char)(irqsb & 15));
    pnp_ldn(4); wr16(0x60, pmpu); pnp_w(0x70, (unsigned char)(irqmpu & 15));
}

/* GF1 */
static void gf1_w8(unsigned char r, unsigned char v) { outp(p3xr + 3, r); outp(p3xr + 5, v); }
static unsigned char gf1_r8(unsigned char r) { outp(p3xr + 3, r); return inp(p3xr + 5); }
static void gf1_w16(unsigned char r, unsigned v) { outp(p3xr + 3, r); outpw(p3xr + 4, v); }
static void gf1_poke(unsigned long a, unsigned char v) { gf1_w16(0x43, (unsigned)a); gf1_w8(0x44, (unsigned char)(a >> 16)); outp(p3xr + 7, v); }
static unsigned char gf1_peek(unsigned long a) { gf1_w16(0x43, (unsigned)a); gf1_w8(0x44, (unsigned char)(a >> 16)); return inp(p3xr + 7); }
static void gf1_reset(void) { gf1_w8(0x4C, 0); iw_delay(1); gf1_w8(0x4C, 1); iw_delay(1); } /* 58F5:0E39 */

/* codec */
static void cw(unsigned char i, unsigned char v) { outp(pcodar, i); outp(pcodar + 1, v); }
static unsigned char cr(unsigned char i) { outp(pcodar, i); return inp(pcodar + 1); }

/* SETUP's card open, 1B5DB: find, key + wake, GF1 reset, codec mode 3, outputs, I17, UMCR, GF1 run, config write */
static void iw_open(void) {
    pnp_key(); pnp_wake(csn);
    gf1_reset();
    cw(0x0C, 0x6C);
    cw(0x19, (unsigned char)(cr(0x19) & 0x80)); cw(0x1B, (unsigned char)(cr(0x1B) & 0x80));
    cw(0x19, (unsigned char)(cr(0x19) & 0x7F)); cw(0x1B, (unsigned char)(cr(0x1B) & 0x7F));
    cw(0x11, 0xC2);
    outp(p2xr, 0x0B);
    gf1_w8(0x4C, 0x07);
    iw_write_config();
}

static int iw_start(void) {
    if (!iw_find()) { printf("UltraSound PnP card (GRV0001) not found\n"); return 0; }
    pnp_key(); pnp_wake(csn);
    pnp_ldn(0); pnp_w(0x30, 1);           /* 1C88C: 5C0D:0429(0,1) */
    iw_read_config();
    printf("card CSN %u, read port %Xh: 2X0 %Xh 3X0 %Xh codec %Xh IRQ %u/%u DMA %u/%u, SB %Xh IRQ %u, MPU %Xh IRQ %u\n",
        csn, rdp, p2xr, p3xr, pcodar, irq1, irq2, dma1, dma2, psb, irqsb, pmpu, irqmpu);
    return 1;
}
