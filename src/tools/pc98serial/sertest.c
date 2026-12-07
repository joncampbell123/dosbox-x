/* SERTEST: PC-98 RS-232C test under DOS. Talks to the Intel 8251 USART of COM1 directly (data port 30h,
 * mode/command/status port 32h, baud rate from PIT channel 2 at ports 75h/77h, CI/CS/CD on port 33h), and
 * through DOSBox-X's modem backend (serial1=modem) dials a TCP server, then exchanges a line each way:
 *
 *   AT                     -> OK
 *   ATDT127.0.0.1:<port>   -> CONNECT
 *   the server sends       FROM-HOST
 *   the program sends      HELLO-FROM-PC98
 *
 * Writes SERTEST.LOG (PASSED or FAILED on the last line). pc98sertest.py runs it with a server and checks
 * both sides.
 *
 * Timing uses the DOS time (INT 21h AH=2Ch): the C library's clock() reads the IBM PC BIOS tick count,
 * which a PC-98 BIOS does not keep, so it never advances there.
 *
 * Build (Open Watcom): wcl -bt=dos -ml sertest.c
 * Run: sertest <port> */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <conio.h>
#include <dos.h>

static FILE *lg;

/* hundredths of a second since midnight (PC-98 DOS may count whole seconds only) */
static long now(void) {
	struct dostime_t t;
	_dos_gettime(&t);
	return (((long)t.hour * 60L + t.minute) * 60L + t.second) * 100L + t.hsecond;
}

static long since(long start) {
	long d = now() - start;
	if (d < 0) d += 24L * 60L * 60L * 100L;	/* midnight */
	return d;
}

static void wait_s(int s) {
	long t = now();
	while (since(t) < s * 100L);
}

static int tx(const char *s) {
	while (*s) {
		long t = now();
		while (!(inp(0x32) & 0x01))		/* TxRDY */
			if (since(t) > 300) { fprintf(lg,"TxRDY timeout\n"); return 0; }
		outp(0x30,*s++);
	}
	return 1;
}

/* receive for up to s seconds, or until the text contains want */
static void rx(char *buf,int max,int s,const char *want) {
	int n = 0; long t = now();
	buf[0] = 0;
	while (since(t) < s * 100L) {
		if (inp(0x32) & 0x02) {			/* RxRDY */
			int c = inp(0x30);
			if (n < max - 1) { buf[n++] = (char)c; buf[n] = 0; }
			if (want && strstr(buf,want)) break;
		}
	}
}

static void show(const char *what,const char *b) {
	fprintf(lg,"%s: \"",what);
	for (;*b;b++) {
		if (*b == '\r') fputs("\\r",lg);
		else if (*b == '\n') fputs("\\n",lg);
		else fputc(*b,lg);
	}
	fprintf(lg,"\"\n");
	fflush(lg);
}

int main(int argc,char **argv) {
	static char buf[512];
	char cmd[64];
	int ok = 1;

	lg = fopen("SERTEST.LOG","w");
	if (lg == NULL) return 2;
	if (argc < 2) { fprintf(lg,"usage: sertest <port>\nFAILED\n"); fclose(lg); return 2; }

	/* baud rate: PIT channel 2, mode 3, count 16 (9600 baud with x16 at 2.4576 MHz; the modem ignores it) */
	outp(0x77,0xB6); outp(0x75,16); outp(0x75,0);
	/* 8251: the usual reset sequence, mode 4Eh (asynchronous x16, 8 bits, no parity, 1 stop bit),
	 * command 37h (TxEN, DTR, RxE, error reset, RTS) */
	outp(0x32,0x00); outp(0x32,0x00); outp(0x32,0x00); outp(0x32,0x40);
	outp(0x32,0x4E); outp(0x32,0x37);
	fprintf(lg,"status %02x, port 33h %02x\n",inp(0x32),inp(0x33));

	if (!tx("AT\r")) ok = 0;
	rx(buf,sizeof(buf),3,"OK"); show("AT",buf);
	if (!strstr(buf,"OK")) ok = 0;

	sprintf(cmd,"ATDT127.0.0.1:%s\r",argv[1]);
	if (!tx(cmd)) ok = 0;
	rx(buf,sizeof(buf),8,"CONNECT"); show("ATDT",buf);
	if (!strstr(buf,"CONNECT")) ok = 0;
	/* CD is port 33h bit 5, active low */
	fprintf(lg,"port 33h %02x, carrier %s\n",inp(0x33),(inp(0x33) & 0x20) ? "off" : "on");
	if (inp(0x33) & 0x20) ok = 0;

	rx(buf,sizeof(buf),5,"FROM-HOST"); show("from the server",buf);
	if (!strstr(buf,"FROM-HOST")) ok = 0;

	if (!tx("HELLO-FROM-PC98\r\n")) ok = 0;
	wait_s(2);					/* let the modem send it before the program ends */

	fprintf(lg,"%s\n",ok ? "PASSED" : "FAILED");
	fclose(lg);
	return ok ? 0 : 1;
}
