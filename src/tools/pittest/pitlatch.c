/* In which order the timer chip (8254, counter 2) returns the bytes of its count when reads of it interrupt each other,
 * as those of an interrupt handler and of the program it interrupts. See README.md. */
#include <conio.h>
#include <i86.h>
#include <stdio.h>
#include <string.h>

#define RUNS 32

/* steps: b = read-back command (status and count), c = latch command, r = read a byte.
 * expected: S = status, L and H = low and high byte of the count */
static const struct { const char *name,*steps,*expected; } tests[] = {
	{ "latch command",				"crrcrr",	"LHLH" },
	{ "read-back command",				"brrrbrrr",	"SLHSLH" },
	{ "no latch",					"rrrr",		"LHLH" },
	{ "interrupted before the status",		"bbrrrrrrbrrr",	"SLHLHLSLH" },
	{ "interrupted after the status",		"brbrrrrrbrrr",	"SSLHLHSLH" },
	{ "interrupted after the low byte",		"brrbrrrrbrrr",	"SLSHLHSLH" },
	{ "one byte of each latched count",		"crcrcrcr",	"LHLH" },
	{ "half a count without latch, then a latch",	"rcrrcrr",	"LLHLH" }
};

int main(void) {
	static unsigned char got[RUNS][16];
	unsigned int t,r,n = 0,s,bad = 0;
	unsigned char old = (unsigned char)inp(0x61);
	char res[16];

	outp(0x61,(old & 0xFC) | 1); /* counter 2 counts, speaker off */
	for (t=0;t < sizeof(tests)/sizeof(tests[0]);t++) {
		for (r=0;r < RUNS;r++) {
			volatile unsigned int wait;

			outp(0x43,0xB4); /* low and high byte, mode 2 */
			outp(0x42,0x00);
			outp(0x42,0x60); /* the high byte is 40h to 5Fh for the next 6.8 ms */
			for (wait=0;wait < 20+r*3;wait++) inp(0x61);
			_disable();
			for (n=0,s=0;tests[t].steps[s];s++) {
				if (tests[t].steps[s] == 'b') outp(0x43,0xC8);
				else if (tests[t].steps[s] == 'c') outp(0x43,0x80);
				else got[r][n++] = (unsigned char)inp(0x42);
			}
			_enable();
		}
		for (s=0;s < n;s++) {
			unsigned int high = 0,status = 0;

			for (r=0;r < RUNS;r++) {
				if ((got[r][s] & 0xE0) == 0x40) high++;
				if ((got[r][s] & 0x3F) == 0x34) status++;
			}
			res[s] = high == RUNS ? 'H' : (status == RUNS ? 'S' : 'L');
		}
		res[n] = 0;
		if (strcmp(res,tests[t].expected)) bad++;
		printf("%-42s %-10s %s\n",tests[t].name,res,strcmp(res,tests[t].expected) ? tests[t].expected : "as expected");
	}
	outp(0x43,0xB6);
	outp(0x61,old);
	printf("%u of %u differ\n",bad,t);
	return bad != 0;
}
