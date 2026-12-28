/* Carries out the seeks and reads in OPS.TXT and prints the results, see isobig.py */
#include <stdio.h>
#include <stdlib.h>
#include <malloc.h>
#include <dos.h>
#include <fcntl.h>

int main(void) {
	static char line[128], name[80];
	unsigned char far *buf = (unsigned char far *)_fmalloc(65000u);
	FILE *ops = fopen("OPS.TXT", "r");
	int handle = -1;

	if (!ops || !buf) {
		printf("no OPS.TXT or no memory\n");
		return 1;
	}
	while (fgets(line, sizeof(line), ops)) {
		unsigned long a = 0, b = 0;
		if (line[0] == 'O') {
			if (handle != -1) _dos_close(handle);
			handle = -1;
			sscanf(line + 1, "%s", name);
			if (_dos_open(name, O_RDONLY, &handle)) handle = -1;
			printf("O %s %s\n", name, handle == -1 ? "failed" : "ok");
		}
		else if (line[0] == 'S') { /* how, distance */
			union REGS r;
			sscanf(line + 1, "%lu %lu", &a, &b);
			r.x.ax = 0x4200 + (unsigned)a;
			r.x.bx = handle;
			r.x.cx = (unsigned)(b >> 16);
			r.x.dx = (unsigned)b;
			intdos(&r, &r);
			if (r.x.cflag) printf("S failed %u\n", r.x.ax);
			else printf("S %lu\n", (unsigned long)r.x.dx << 16 | r.x.ax);
		}
		else if (line[0] == 'R') {
			unsigned got = 0, i;
			unsigned long h = 0;
			sscanf(line + 1, "%lu", &a);
			if (_dos_read(handle, buf, (unsigned)a, &got)) printf("R failed\n");
			else {
				for (i = 0; i < got; i++) h = h * 33 + buf[i];
				printf("R %u %08lX\n", got, h);
			}
		}
	}
	printf("DONE\n");
	return 0;
}
