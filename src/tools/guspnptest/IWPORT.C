/* SETUP.EXE's UltraSound port test (1C1A0) and MPU port test (1C6C0): move the card's decode out of the way,
   check that the ports read FFh (no other device there), then move the card to the port.
   IWPORT GUS base | IWPORT MPU base      exit code 0 = passed */
#include "IWLIB.H"
static const unsigned gusoff[] = { 0x0, 0x6, 0x8, 0x9, 0xA, 0xB, 0xC, 0xD, 0xE, 0xF, 0x100, 0x101, 0x102, 0x103, 0x104, 0x105, 0x107, 0x10C, 0x10D, 0x10E, 0x10F, 0xFFFF };
static const unsigned mpuoff[] = { 0x0, 0x1, 0xFFFF };
int main(int argc, char **argv) {
    unsigned base, i; const unsigned *off; int mpu, ok = 1;
    if (argc < 3) { printf("usage: IWPORT GUS|MPU base\n"); return 2; }
    mpu = (argv[1][0] == 'M' || argv[1][0] == 'm');
    base = (unsigned)strtoul(argv[2], NULL, 16);
    off = mpu ? mpuoff : gusoff;
    if (!iw_start()) return 2;
    if (mpu) pmpu = 0; else { p2xr = 0; p3xr = 0x100; pcodar = 0x10C; }   /* 1B2B5 derives 3X0 and PCODAR from 2X0 */
    iw_open();
    for (i = 0; off[i] != 0xFFFF; i++) {
        unsigned char v = (unsigned char)inp(base + off[i]);
        if (v != 0xFF) { printf("port %Xh reads %02Xh: in use\n", base + off[i], v); ok = 0; break; }
    }
    if (mpu) pmpu = base; else { p2xr = base; p3xr = base + 0x100; pcodar = base + 0x10C; }
    iw_open();
    pnp_wfk();
    printf("%s port %Xh %s\n", mpu ? "MPU" : "UltraSound", base, ok ? "passed" : "failed");
    return ok ? 0 : 1;
}
