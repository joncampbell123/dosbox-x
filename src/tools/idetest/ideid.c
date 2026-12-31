/* ideid.c: the drives on the two IDE channels, as they identify themselves (IDENTIFY DEVICE, IDENTIFY PACKET DEVICE).
 * One line for each drive in IDEID.LOG: position, kind, model, serial number.
 *
 * wcl -q -bt=dos -l=dos -ms -3 ideid.c */
#include <stdio.h>
#include <conio.h>
#include <dos.h>

static unsigned short id[256];

/* until BSY is clear and one of the bits is set. 0 if that never happens */
static int wait_for(unsigned base,unsigned char bits) {
	unsigned long far *ticks = (unsigned long far*)MK_FP(0x40,0x6C);
	const unsigned long start = *ticks;

	while (*ticks - start < 40ul) {
		const unsigned char st = (unsigned char)inp(base + 7);
		if (!(st & 0x80) && (st & bits)) return 1;
	}
	return 0;
}

static void text(char *to,unsigned word,unsigned words) {
	unsigned i,n = 0;

	for (i=0;i < words;i++) {
		to[n++] = (char)(id[word + i] >> 8u);
		to[n++] = (char)(id[word + i] & 0xFFu);
	}
	while (n > 0 && (to[n-1] == ' ' || to[n-1] == 0)) n--;
	to[n] = 0;
}

int main(void) {
	static const unsigned bases[2] = { 0x1F0, 0x170 };
	char model[41],serial[21];
	unsigned c,d,i,packet;
	FILE *f = fopen("IDEID.LOG","w");

	if (f == NULL) return 1;
	for (c=0;c < 2;c++) for (d=0;d < 2;d++) {
		const unsigned b = bases[c];

		outp(b + 0x206,0x02); /* no interrupts */
		outp(b + 6,d ? 0xB0 : 0xA0);
		if (!wait_for(b,0x40)) continue; /* nothing there */
		for (packet=0;packet < 2;packet++) {
			outp(b + 7,packet ? 0xA1 : 0xEC);
			if (wait_for(b,0x09) && !(inp(b + 7) & 0x01)) break; /* DRQ without ERR */
		}
		if (packet == 2) {
			fprintf(f,"%u%c does not identify itself\n",c + 1,d ? 's' : 'm');
			continue;
		}
		for (i=0;i < 256;i++) id[i] = inpw(b);
		text(model,27,20);
		text(serial,10,10);
		fprintf(f,"%u%c %s [%s] [%s]\n",c + 1,d ? 's' : 'm',packet ? "cdrom" : "disk",model,serial);
	}
	for (c=0;c < 2;c++) {
		outp(bases[c] + 6,0xA0);
		(void)inp(bases[c] + 7);
		outp(bases[c] + 0x206,0x00);
	}
	fprintf(f,"end\n");
	fclose(f);
	return 0;
}
