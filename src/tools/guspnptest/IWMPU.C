/* IWMPU [gusbase] [mpubase]: InterWave MPU-401 emulation through the general purpose registers.
 * Plays both sides: the TSR side (NMI handler, back door at 2XB) and the application side (MPU-401
 * reset + ACK, UART mode + ACK, MIDI bytes). Assumes IWINIT has configured the card (P3XR = 2X0 + 100h). */
#include <stdio.h>
#include <stdlib.h>
#include <conio.h>
#include <dos.h>

static unsigned gbase = 0x240, mbase = 0x332, p3xr;
static unsigned char urcr = 0;
static volatile unsigned nmis = 0, cmds = 0, datas = 0, last_cmd = 0, spurious = 0;
static volatile unsigned char rx[16];
static void (__interrupt __far *old2)(void);

static void gf1w(unsigned char reg, unsigned char v) { outp(p3xr + 3, reg); outp(p3xr + 5, v); }
static unsigned char gf1r(unsigned char reg) { outp(p3xr + 3, reg); return (unsigned char)inp(p3xr + 5); }
static void hidx(unsigned char i) { outp(gbase + 0xF, (urcr & 0xF8) | i); }

static void __interrupt __far nmi(void) {
	unsigned char s = (unsigned char)inp(gbase + 0xF), v;
	nmis++;
	if (s & 0x08) {		/* application wrote the command port (UGP1I IN) */
		hidx(1); v = (unsigned char)inp(gbase + 0xB);
		cmds++; last_cmd = v;
		if (v == 0xFF || v == 0x3F) { hidx(2); outp(gbase + 0xB, 0xFE); hidx(1); outp(gbase + 0xB, 0x00); }	/* ACK, DSR+DRR active */
		else { hidx(1); outp(gbase + 0xB, 0x80); }
	}
	if (s & 0x20) {		/* application wrote the data port (UGP2I IN) */
		hidx(2); v = (unsigned char)inp(gbase + 0xB);
		if (datas < 16) rx[datas] = v;
		datas++;
		hidx(1); outp(gbase + 0xB, 0x80);
	}
	if (!(s & 0x28)) spurious++;
	hidx(5); outp(gbase + 0xB, 0);	/* UCLRII */
	outp(gbase + 0xF, urcr);
}

/* application side, as MPUTEST */
static int wait_out(void) { long n; for (n = 0; n < 100000L; n++) if (!(inp(mbase+1) & 0x40)) return 1; return 0; }
static int wait_in(void) { long n; for (n = 0; n < 100000L; n++) if (!(inp(mbase+1) & 0x80)) return 1; return 0; }
static int cmd(unsigned char c, const char *name) {
	int v;
	if (!wait_out()) { printf("%s: DRR never ready (status %02X)\n", name, inp(mbase+1)); return 0; }
	outp(mbase+1, c);
	if (!wait_in()) { printf("%s: no data (status %02X)\n", name, inp(mbase+1)); return 0; }
	v = inp(mbase);
	printf("%s: read %02X%s, status now %02X\n", name, v, v == 0xFE ? " (ACK)" : "", inp(mbase+1));
	return v == 0xFE;
}

int main(int argc, char **argv) {
	static const unsigned char note[] = { 0x90, 60, 100, 0x80, 60, 0 };
	unsigned char mix, uici, iveri, cmpt;
	int ok = 1, i;
	if (argc > 1) gbase = (unsigned)strtoul(argv[1], NULL, 16);
	if (argc > 2) mbase = (unsigned)strtoul(argv[2], NULL, 16);
	p3xr = gbase + 0x100;
	printf("GUS %03X, P3XR %03X, MPU emulation at %03X\n", gbase, p3xr, mbase);
	printf("before: %03X/%03X read %02X/%02X\n", mbase, mbase + 1, inp(mbase), inp(mbase + 1));

	iveri = gf1r(0x5B); gf1w(0x5B, iveri & ~0x0A);	/* USRR readable, no UART swap */
	cmpt = gf1r(0x59);
	gf1w(0x59, (unsigned char)((cmpt & 0xF0) | (((mbase + 1) >> 8) & 3) | (((mbase >> 8) & 3) << 2)));
	gf1w(0x5C, 0x00);	/* IEMUAI: all emulation reads/writes enabled */
	gf1w(0x5D, 0x03);	/* IEMUBI: write interrupts on, read interrupts off, hardware DSR/DRR */
	printf("ICMPTI %02X->%02X IEMUAI %02X IEMUBI %02X IVERI %02X\n", cmpt, gf1r(0x59), gf1r(0x5C), gf1r(0x5D), gf1r(0x5B));

	urcr = 0; outp(gbase + 0xF, 3); outp(gbase + 0xB, (mbase + 1) & 0xFF);	/* UGPA1I: command/status */
	outp(gbase + 0xF, 4); outp(gbase + 0xB, mbase & 0xFF);				/* UGPA2I: data */
	outp(gbase + 0xF, 3); i = inp(gbase + 0xB); outp(gbase + 0xF, 4);
	printf("UGPA1I %02X UGPA2I %02X\n", i, inp(gbase + 0xB));

	mix = (unsigned char)inp(gbase);	/* InterWave reads UMCR back */
	outp(gbase, mix | 0x40); outp(gbase + 0xF, 0); uici = (unsigned char)inp(gbase + 0xB);
	outp(gbase + 0xB, uici | 0x80);	/* emulation interrupts to NMI */
	outp(gbase, mix);
	printf("UMCR %02X UICI %02X\n", mix, uici);

	outp(gbase + 0xF, 1); outp(gbase + 0xB, 0x80);	/* UGP1I OUT: no data, ready */
	old2 = _dos_getvect(2); _dos_setvect(2, nmi);
	urcr = 0x40 | 0x10 | 0x08; outp(gbase + 0xF, urcr);	/* GP access + both GP interrupts */

	printf("mapped: %03X/%03X status %02X\n", mbase, mbase + 1, inp(mbase + 1));
	ok &= cmd(0xFF, "reset");
	ok &= cmd(0x3F, "UART mode");
	for (i = 0; i < 6; i++) { if (!wait_out()) { printf("data %d: DRR stuck\n", i); ok = 0; break; } outp(mbase, note[i]); }
	if (!wait_out()) ok = 0;
	printf("NMIs %u (spurious %u), commands %u (last %02X), data %u:", nmis, spurious, cmds, last_cmd, datas);
	for (i = 0; i < 6 && i < (int)datas; i++) printf(" %02X", rx[i]);
	printf("\n");
	if (cmds != 2 || datas != 6) ok = 0;
	for (i = 0; i < 6; i++) if (rx[i] != note[i]) ok = 0;

	urcr = 0; outp(gbase + 0xF, 0);	/* unmap */
	_dos_setvect(2, old2);
	outp(gbase, mix | 0x40); outp(gbase + 0xF, 0); outp(gbase + 0xB, uici); outp(gbase, mix);
	printf("after: %03X/%03X read %02X/%02X\n", mbase, mbase + 1, inp(mbase), inp(mbase + 1));
	/* IVERI[1]: the MIDI UART in MPU-401 order, status at P3XR+1 */
	{
		unsigned char a, b, c, d;
		gf1w(0x5B, (iveri & ~0x08) | 0x02);
		outp(p3xr + 1, 0x03); outp(p3xr + 1, 0x00);	/* GMCR: master reset, then out of reset */
		a = (unsigned char)inp(p3xr + 1); b = (unsigned char)inp(p3xr);
		gf1w(0x5B, iveri & ~0x0A);
		c = (unsigned char)inp(p3xr); d = (unsigned char)inp(p3xr + 1);
		printf("IVERI[1] swap: status at %03X %02X (unswapped at %03X %02X), data %02X/%02X\n", p3xr + 1, a, p3xr, c, b, d);
		if (!(a & 0x02) || a != c) ok = 0;
		gf1w(0x5B, iveri);
	}
	printf(ok ? "MPU emulation test passed\n" : "MPU emulation test failed\n");
	return ok ? 0 : 1;
}
