/* SERTEST: PC-98 RS-232C test under DOS. Talks to the Intel 8251 USART of COM1 directly (data port 30h,
 * mode/command/status port 32h, baud rate from PIT channel 2 at ports 75h/77h, CI/CS/CD on port 33h), and
 * through DOSBox-X's modem backend (serial1=modem) dials a TCP server, then exchanges a line each way:
 *
 *   AT                     -> OK
 *   ATDT127.0.0.1:<port>   -> CONNECT
 *   the server sends       FROM-HOST
 *   the program sends      HELLO-FROM-PC98
 *
 * Then the extensions of later PC-9821 models:
 *   FIFO mode (ports 130h-138h): 136h bit 6 toggles, FIFO-HOST received and FIFO-PC98 sent through 130h
 *   V-FAST mode (port 13Ah): written and read back
 *   port 34h: CD reads on in bit 2; with signal change interrupts on for CD (A0h), the program sends BYE,
 *   the server hangs up, and IRQ 4 (INT 0Ch) must come with CD off
 *
 * With a channel argument of 2 or 3 it tests COM2 or COM3 of the PC-9861K extension board instead
 * (data B1h/B9h, status/mode/command B3h/BBh, control B0h/B2h, rate jumper instead of the PIT): the
 * control port must read the factory interrupt level (INT0 = IRQ 3 for COM2, INT5 = IRQ 12 for COM3),
 * FROM-HOST is received through the RxRDY interrupt, and the program sends HELLO-FROM-COM2/3. With a
 * third argument f the board must be a PC-9801-101: register 3 bit 6 behind the index port (B4h/B6h)
 * toggles, port B8h reads DIP switch 2-2 on, the speed register (5) reads back, and in FIFO mode FIFO-HOST
 * is received and FIFO-COM2/3 sent through register 0. Without it the FIFO registers must be absent.
 *
 * Writes SERTEST.LOG, or SERTEST2.LOG / SERTEST3.LOG (PASSED or FAILED on the last line). pc98sertest.py
 * runs it with a server and checks both sides.
 *
 * Timing uses the DOS time (INT 21h AH=2Ch): the C library's clock() reads the IBM PC BIOS tick count,
 * which a PC-98 BIOS does not keep, so it never advances there.
 *
 * Build (Open Watcom): wcl -bt=dos -ml sertest.c
 * Run: sertest <port> [2|3 [f]] */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <conio.h>
#include <dos.h>

static FILE *lg;
static unsigned dport = 0x30, sport = 0x32;	/* data and status/mode/command ports of the channel */
static volatile char irq_buf[256];
static volatile unsigned irq_len;
static volatile unsigned irq_count;
static volatile unsigned char irq_port34;

static void __interrupt __far irq4(void) {
	irq_port34 = (unsigned char)inp(0x34);	/* acknowledges the signal change interrupt */
	irq_count++;
	outp(0x00,0x20);			/* EOI to the master 8259 */
}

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
		while (!(inp(sport) & 0x01))		/* TxRDY */
			if (since(t) > 300) { fprintf(lg,"TxRDY timeout\n"); return 0; }
		outp(dport,*s++);
	}
	return 1;
}

/* transmit through the FIFO (130h, line status 132h bit 1 TxRDY) */
static int tx_fifo(const char *s) {
	while (*s) {
		long t = now();
		while (!(inp(0x132) & 0x02))
			if (since(t) > 300) { fprintf(lg,"FIFO TxRDY timeout\n"); return 0; }
		outp(0x130,*s++);
	}
	return 1;
}

/* receive for up to s seconds, or until the text contains want; through the 8251 or the FIFO */
static void rx_port(char *buf,int max,int s,const char *want,int fifo) {
	int n = 0; long t = now();
	buf[0] = 0;
	while (since(t) < s * 100L) {
		if (fifo ? (inp(0x132) & 0x04) : (inp(sport) & 0x02)) {	/* RxRDY */
			int c = inp(fifo ? 0x130 : dport);
			if (n < max - 1) { buf[n++] = (char)c; buf[n] = 0; }
			if (want && strstr(buf,want)) break;
		}
	}
}

static void rx(char *buf,int max,int s,const char *want) {
	rx_port(buf,max,s,want,0);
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

/* RxRDY interrupt of a PC-9861K channel: collect the received bytes */
static void __interrupt __far irq_board(void) {
	while (inp(sport) & 0x02) {
		const char c = (char)inp(dport);
		if (irq_len < sizeof(irq_buf) - 1) irq_buf[irq_len++] = c;
	}
	if (sport == 0xBB) outp(0x08,0x20);	/* IRQ 12: EOI to the slave 8259 too */
	outp(0x00,0x20);
}

/* PC-9801-101 FIFO register access through the index/data pair */
static unsigned fifo_index;

static int freg(int reg) {
	outp(fifo_index,reg);
	return inp(fifo_index + 1);
}

static void freg_out(int reg,int val) {
	outp(fifo_index,reg);
	outp(fifo_index + 1,val);
}

/* PC-9801-101: receive want through register 0, then send text */
static int board_fifo_test(int ch) {
	static char buf[512];
	char text[32];
	int ok = 1, a, b, n = 0;
	long t;

	a = freg(3); b = freg(3);
	fprintf(lg,"PC-9801-101: register 3 %02xh %02xh, port B8h %02xh\n",a,b,inp(0xB8));
	if (!((a ^ b) & 0x40)) { fprintf(lg,"no FIFO (register 3 bit 6 does not toggle)\n"); return 0; }
	if (inp(0xB8) & 0x08) { fprintf(lg,"DIP switch 2-2 reads off\n"); ok = 0; }
	freg_out(5,0x0A);				/* 9600 bps (the modem ignores it) */
	if (freg(5) != 0x0A) { fprintf(lg,"speed register reads %02xh\n",freg(5)); ok = 0; }
	freg_out(4,0x07);				/* FIFO mode, reset both FIFOs */
	if (!(freg(4) & 1)) { fprintf(lg,"FIFO control reads %02xh\n",freg(4)); ok = 0; }

	buf[0] = 0; t = now();
	while (since(t) < 500 && !strstr(buf,"FIFO-HOST")) {
		if (freg(1) & 0x04) {			/* RxRDY */
			const int c = freg(0);
			if (n < (int)sizeof(buf) - 1) { buf[n++] = (char)c; buf[n] = 0; }
		}
	}
	show("from the server (FIFO)",buf);
	if (!strstr(buf,"FIFO-HOST")) ok = 0;

	sprintf(text,"FIFO-COM%d\r\n",ch);
	for (a = 0; text[a]; a++) {
		t = now();
		while (!(freg(1) & 0x02))		/* TxRDY */
			if (since(t) > 300) { fprintf(lg,"FIFO TxRDY timeout\n"); return 0; }
		freg_out(0,text[a]);
	}
	t = now();
	while (!(freg(1) & 0x01) && since(t) < 300);	/* TxEMPTY */
	freg_out(4,0x00);
	return ok;
}

/* COM2 or COM3 on the PC-9861K: AT, dial, receive by interrupt, send; on the PC-9801-101 then FIFO mode */
static int board_test(int ch,const char *port,int fifo) {
	static char buf[512];
	char cmd[64], hello[32];
	int ok = 1, i;
	const unsigned ctl = (ch == 2) ? 0xB0 : 0xB2;
	const int vec = (ch == 2) ? 0x0B : 0x14;	/* IRQ 3 (master base 08h), IRQ 12 (slave base 10h) */
	const int want_level = (ch == 2) ? 0 : 2;	/* INT0, INT5 */
	void (__interrupt __far *old)(void);
	int mmask, smask;
	long t;

	dport = (ch == 2) ? 0xB1 : 0xB9; sport = dport + 2;
	fprintf(lg,"COM%d: control %02xh, status %02x\n",ch,inp(ctl),inp(sport));
	if ((inp(ctl) & 3) != want_level) { fprintf(lg,"interrupt level %d, expected %d\n",inp(ctl) & 3,want_level); ok = 0; }
	if (inp(sport) == 0xFF) ok = 0;

	outp(sport,0x00); outp(sport,0x00); outp(sport,0x00); outp(sport,0x40);
	outp(sport,0x4E); outp(sport,0x37);
	outp(ctl,0x00);					/* interrupts off */

	if (!tx("AT\r")) ok = 0;
	rx(buf,sizeof(buf),3,"OK"); show("AT",buf);
	if (!strstr(buf,"OK")) ok = 0;
	sprintf(cmd,"ATDT127.0.0.1:%s\r",port);
	if (!tx(cmd)) ok = 0;
	rx(buf,sizeof(buf),8,"CONNECT"); show("ATDT",buf);
	if (!strstr(buf,"CONNECT")) ok = 0;
	fprintf(lg,"control %02xh after connect (bit 5 = CD, active low)\n",inp(ctl));
	if (inp(ctl) & 0x20) ok = 0;

	/* receive FROM-HOST through the RxRDY interrupt */
	old = _dos_getvect(vec);
	mmask = inp(0x02); smask = inp(0x0A);
	_disable();
	_dos_setvect(vec,irq_board);
	if (ch == 2) outp(0x02,mmask & ~0x08);
	else { outp(0x0A,smask & ~0x10); outp(0x02,mmask & ~0x80); }
	outp(ctl,0x01);					/* RxRDY interrupt */
	_enable();
	t = now();
	while (since(t) < 500) {
		irq_buf[irq_len] = 0;
		if (strstr((const char *)irq_buf,"FROM-HOST")) break;
	}
	_disable();
	outp(ctl,0x00);
	outp(0x02,mmask); outp(0x0A,smask);
	_dos_setvect(vec,old);
	_enable();
	irq_buf[irq_len] = 0;
	for (i = 0; i <= (int)irq_len; i++) buf[i] = irq_buf[i];
	show("from the server (interrupt)",buf);
	if (!strstr(buf,"FROM-HOST")) ok = 0;

	sprintf(hello,"HELLO-FROM-COM%d\r\n",ch);
	if (!tx(hello)) ok = 0;
	t = now();
	while (!(inp(sport) & 0x04) && since(t) < 300);	/* TxEMPTY */

	fifo_index = (ch == 2) ? 0xB4 : 0xB6;
	if (fifo) {
		if (!board_fifo_test(ch)) ok = 0;
	}
	else if (inp(fifo_index) != 0xFF || inp(0xB8) != 0xFF) {
		fprintf(lg,"PC-9801-101 ports present: %02xh, B8h %02xh\n",inp(fifo_index),inp(0xB8));
		ok = 0;
	}
	wait_s(2);
	return ok;
}

int main(int argc,char **argv) {
	static char buf[512];
	char cmd[64];
	int ok = 1;

	if (argc >= 3 && (argv[2][0] == '2' || argv[2][0] == '3')) {
		const int ch = argv[2][0] - '0';
		lg = fopen(ch == 2 ? "SERTEST2.LOG" : "SERTEST3.LOG","w");
		if (lg == NULL) return 2;
		ok = board_test(ch,argv[1],argc >= 4 && argv[3][0] == 'f');
		fprintf(lg,"%s\n",ok ? "PASSED" : "FAILED");
		fclose(lg);
		return ok ? 0 : 1;
	}
	lg = fopen("SERTEST.LOG","w");
	if (lg == NULL) return 2;
	if (argc < 2) { fprintf(lg,"usage: sertest <port> [2|3]\nFAILED\n"); fclose(lg); return 2; }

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
	{
		/* wait for TxEMPTY: resetting the transmit FIFO below discards anything not sent yet */
		long t = now();
		while (!(inp(0x32) & 0x04) && since(t) < 300);
	}

	/* FIFO mode */
	{
		const int a = inp(0x136) & 0x40, b = inp(0x136) & 0x40;
		fprintf(lg,"port 136h bit 6 %s\n",(a != b) ? "toggles (FIFO present)" : "does not toggle");
		if (a == b) ok = 0;
	}
	outp(0x138,0x07);				/* FIFO mode, reset both FIFOs */
	fprintf(lg,"FIFO mode: 138h %02x, 132h %02x, 134h %02x\n",inp(0x138),inp(0x132),inp(0x134));
	if (!(inp(0x138) & 1)) ok = 0;
	rx_port(buf,sizeof(buf),5,"FIFO-HOST",1); show("from the server (FIFO)",buf);
	if (!strstr(buf,"FIFO-HOST")) ok = 0;
	if (!tx_fifo("FIFO-PC98\r\n")) ok = 0;
	{
		long t = now();
		while (!(inp(0x132) & 0x01) && since(t) < 300);	/* TxEMPTY */
	}
	outp(0x138,0x00);				/* back to the 8251 */

	/* V-FAST mode: 115200 bps, read back, then back to PIT channel 2 */
	outp(0x13A,0x81);
	fprintf(lg,"port 13Ah %02x after writing 81h\n",inp(0x13A));
	if (inp(0x13A) != 0x81) ok = 0;
	outp(0x13A,0x00);

	/* port 34h: CD state, then a CD change interrupt when the server hangs up */
	fprintf(lg,"port 34h %02x (bit 2 = CD)\n",inp(0x34));
	if (!(inp(0x34) & 0x04)) ok = 0;
	{
		void (__interrupt __far *old)(void) = _dos_getvect(0x0C);
		const int mask = inp(0x02);
		long t;
		_disable();
		_dos_setvect(0x0C,irq4);
		outp(0x34,0xA0);			/* signal change interrupts, CD */
		outp(0x02,mask & ~0x10);		/* unmask IRQ 4 */
		_enable();
		if (!tx("BYE\r\n")) ok = 0;
		t = now();
		while (irq_count == 0 && since(t) < 800);
		_disable();
		outp(0x34,0x00);
		outp(0x02,mask);
		_dos_setvect(0x0C,old);
		_enable();
		fprintf(lg,"IRQ 4 count %u, port 34h in the handler %02x\n",irq_count,irq_port34);
		if (irq_count == 0 || (irq_port34 & 0x04)) ok = 0;
	}

	fprintf(lg,"%s\n",ok ? "PASSED" : "FAILED");
	fclose(lg);
	return ok ? 0 : 1;
}
