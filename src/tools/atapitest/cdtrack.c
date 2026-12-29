/* CDTRACK: the tracks of the CD, and sectors of it, for cdtrack.py. wcl -bt=dos -ml cdtrack.c
 * CDTRACK <first sector of each track, and others>: READ(10) and READ CD (sync to EDC/ECC) of these sectors
 * sector+number: one READ(10) of several sectors, that fails in the middle: the data in front of it, the error, its sector */
#define BUFFER 20480 /* several sectors in each data block */
#include "atapi.h"

static unsigned long sum_of(void) {
	unsigned i;
	unsigned long sum = 0;
	for (i = 0; i < got; i++) sum = (sum << 5) + sum + buf[i];
	return sum;
}

static void show(const char *name,unsigned long lba,unsigned e) {
	if (e) {
		command(0x03,0);
		cdb[4] = 18;
		packet(0,0);
		printf("%s %lu: sense %X/%02X\n",name,lba,buf[2] & 15,buf[12]);
		return;
	}
	printf("%s %lu: %u %08lX\n",name,lba,got,sum_of());
}

static void run(unsigned long lba,unsigned n) {
	unsigned e,bytes;
	unsigned long sum;
	command(0x28,lba); cdb[8] = n;
	e = packet(0,0);
	bytes = got;
	sum = sum_of();
	printf("READ %lu+%u: %u %08lX",lba,n,bytes,sum);
	if (e) {
		command(0x03,0); cdb[4] = 18;
		packet(0,0);
		printf(", sense %X/%02X",buf[2] & 15,buf[12]);
		if (buf[0] & 0x80) printf(" at %lu",((unsigned long)buf[3] << 24) + ((unsigned long)buf[4] << 16) + ((unsigned)buf[5] << 8) + buf[6]);
	}
	printf("\n");
}

int main(int argc,char **argv) {
	int i;
	unsigned e;

	command(0x00,0); /* unit attention */
	packet(0,0);
	command(0x03,0); cdb[4] = 18;
	packet(0,0);

	command(0x43,0); /* READ TOC */
	cdb[7] = 2;
	e = packet(0,0);
	printf("tracks: %u",e); /* number/control=start, control 0 for the lead-out */
	for (i = 4; i < buf[1] + 2; i += 8) printf(" %02X/%X=%lu",buf[i + 2],buf[i + 2] == 0xAA ? 0 : buf[i + 1] & 15,((unsigned long)buf[i + 5] << 16) + ((unsigned)buf[i + 6] << 8) + buf[i + 7]);
	printf("\n");
	for (i = 1; i < argc; i++) {
		char *end;
		const unsigned long lba = strtoul(argv[i],&end,10);
		if (*end == '+') {
			run(lba,atoi(end + 1));
			continue;
		}
		command(0x28,lba); cdb[8] = 1;
		show("READ",lba,packet(0,0));
		command(0xBE,lba); cdb[8] = 1; cdb[9] = 0xF8;
		show("READ CD",lba,packet(0,0));
	}
	printf("DONE\n");
	return 0;
}
