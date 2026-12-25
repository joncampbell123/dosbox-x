/* Runs 8080 test programs for CP/M (.COM) in the 8080 mode of the V20 core of DOSBox-X, with the console
 * output functions 2 and 9 of the BDOS. See README.md. usage: cpmtest file.COM */
#define V20_STANDALONE
#include "../../cpu/core_v20.cpp"

static bool done;

/* the code at 0000h and 0005h ends in these ports */
static void IO_WriteB(Bitu port,Bitu) {
	if (port == 0) done = true;
	else if (port == 1) {
		if (reg_cl == 2) putchar(reg_dl);
		else if (reg_cl == 9) for (uint16_t a=reg_dx;V20_READB(SegPhys(ds)+a) != '$';a++) putchar(V20_READB(SegPhys(ds)+a));
		fflush(stdout);
	}
}

int main(int argc,char **argv) {
	FILE *f = argc > 1 ? fopen(argv[1],"rb") : nullptr;
	if (!f) { printf("usage: cpmtest file.COM\n"); return 1; }
	const uint16_t seg = 0x1000;
	uint8_t *const m = mem+seg*16u;
	if (!fread(m+0x100,1,0xe000,f)) return 1;
	fclose(f);
	const uint8_t boot[] = { 0xd3,0x00,0x00,0x00,0x00,0xc3,0x00,0xf0 };	/* OUT 0; ...; JMP F000h */
	const uint8_t bdos[] = { 0xd3,0x01,0xc9 };				/* OUT 1; RET */
	memcpy(m,boot,sizeof(boot)); memcpy(m+0xf000,bdos,sizeof(bdos));
	for (int i=0;i < 4;i++) R.seg[i] = seg;
	reg_bp = 0xf000; v20.ip = 0x100;
	CPU_V20_MDWriteEnable = true; R.flags = 0x7002;
	unsigned long long n = 0;
	while (!done && !halted) { V20_Step(); n++; nwritten = 0; CPU_Cycles = 1000; }
	printf("\n%llu instructions%s\n",n,halted ? ", halted" : "");
	return 0;
}
