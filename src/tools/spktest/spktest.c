/* spktest <mode>: plays the PC speaker, alone and while a register of the FM chip is written all the time.
 * The mode is a list of words, spktest.py has the combinations. For DOS, Open Watcom: wcl -bt=dos -ml spktest.c
 *
 *   tone   600 Hz for 1 s             opl    write to the FM chip every 1.4 to 2.3 ms
 *   notes  600 and 800 Hz in turns    long   4 s
 *   pwm    a sine wave of 994 Hz as digitized sound, mode 0 of the timer
 *   quiet  no sound                   reset  restart the computer in the middle of the sound
 *   pc98   the hardware of a PC-98
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <conio.h>
#include <i86.h>

static int pc98, control = 0x43, counter0 = 0x40, counter2 = 0x42;
static unsigned last;
static unsigned long now;		/* clocks of the timer */

static unsigned long clocks(void) {
	unsigned c;

	_disable();
	outp(control, 0);
	c = inp(counter0);
	c |= (unsigned)inp(counter0) << 8;
	_enable();
	now += (unsigned)(last - c);
	last = c;
	return now;
}

static void note(unsigned count) {
	outp(control, pc98 ? 0x76 : 0xb6);
	outp(counter2, count & 255);
	outp(counter2, count >> 8);
}

int main(int argc, char **argv) {
	static const unsigned char sine[16] = { 36, 48, 58, 65, 67, 65, 58, 48, 36, 24, 14, 7, 5, 7, 14, 24 };
	const char *mode = argc > 1 ? argv[1] : "tone";
	const int pwm = strstr(mode, "pwm") != 0, notes = strstr(mode, "notes") != 0, quiet = strstr(mode, "quiet") != 0;
	const int opl = strstr(mode, "opl") != 0, reset = strstr(mode, "reset") != 0;
	unsigned long len = strstr(mode, "long") ? 4772728UL : 1193182UL, end, next, other;
	unsigned n = 0;
	int p61 = 0;

	pc98 = strstr(mode, "pc98") != 0;
	if (pc98) { control = 0x77; counter0 = 0x71; counter2 = 0x73; len *= 2; }

	/* timer 0 counts down from 65536, one by one */
	outp(control, 0x34); outp(counter0, 0); outp(counter0, 0);
	clocks();
	now = 0;
	while (clocks() < 300000UL);

	if (!pc98) p61 = inp(0x61);
	if (pwm) outp(control, 0x90);
	else if (!quiet) note(pc98 ? 4096 : 1988);
	if (pc98) outp(0x37, 6);
	else if (!quiet) outp(0x61, p61 | 3);

	end = clocks() + len;
	next = other = now;
	while (clocks() < end) {
		if (pwm && now >= next) {		/* 1193182 / 75 / 16 = 994.3 Hz */
			outp(counter2, sine[n++ & 15]);
			next += 75;
		}
		if (notes && now >= next) {		/* every 30 ms */
			note((n++ & 1) ? 1988 : 1491);
			next += 35795UL;
		}
		if (opl && now >= other) {
			outp(pc98 ? 0x188 : 0x388, 0x40);
			outp(pc98 ? 0x18a : 0x389, 0x3f);
			other += 1693 + (rand() & 1023);
		}
		if (reset && now + len / 2 >= end) {
			void (__far *start)(void) = (void (__far *)(void))MK_FP(0xffff, 0);
			*(unsigned __far *)MK_FP(0x40, 0x72) = 0x1234;
			start();
		}
	}
	if (pc98) outp(0x37, 7);
	else outp(0x61, p61 & ~3);
	while (clocks() < end + 200000UL);
	outp(control, 0x36); outp(counter0, 0); outp(counter0, pc98 ? 0x60 : 0);
	return 0;
}
