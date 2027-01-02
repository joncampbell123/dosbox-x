/* USBTEST: test of the USB host controllers and of the storage devices on them under DOS, for DOSBox-X's [usb1] and [usb2].
 *
 * Expects what usbtest.py sets up: an OHCI (or EHCI or xHCI, usbtest.py --ehci, --xhci) and a UHCI controller, each with a hard disk on port 1 whose sectors have their
 * number in each dword (plus the dword's index << 24), and a CD-ROM on port 2 with the same per 2048 byte sector.
 *
 *   - PCI configuration, controller registers, reset and suspend, frame counter, ports: connected, reset, enabled
 *   - control transfers: SET ADDRESS, descriptors, short answers, GET STATUS, requests that are not supported (STALL)
 *   - a device address that nobody listens to
 *   - bulk-only transport: INQUIRY, REQUEST SENSE, READ CAPACITY, reads and writes, short data, halted endpoints, a command
 *     that fails, the host and the drive disagreeing (phase error), invalid command wrapper, reset recovery
 *   - unplugging the CD-ROM drive (IMGMOUNT -u) and plugging it in again
 *   - the USB tablet on port 4 of the first controller: descriptors, HID requests, reports, mouse buttons (sent with the
 *     integration device) that go to the tablet and not to the PS/2 mouse while it is in use, and to that one otherwise
 *   - 4 seconds of reads from both drives, all data checked (for save states), with the speed
 *
 * Writes USBTEST.LOG (PASSED or FAILED on the last line).
 *
 * Build (Open Watcom, 32 bit code because the registers of all but UHCI are above 1 MB): wcl386 -bt=dos -l=causeway usbtest.c */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <conio.h>
#include <dos.h>
#include <i86.h>

typedef unsigned long u32;
typedef unsigned short u16;
typedef unsigned char u8;

#define BUFSIZE		0x10000UL
#define MAXTD		600

enum { OK = 0, STALL = 1, NOANSWER = 2, TIMEOUT = 3 };

static FILE *lg;
static int ohci, ehci, xhci, first, irq_line, ok = 1, ports_n;	/* first: the one of [usb1], not UHCI */
static volatile unsigned irqs, other_irqs;
static volatile u32 seen;
static volatile u8 *mm;
static unsigned io;
static u8 *hcca, *lists, *buf, *wrap;
static u8 toggles[8][16][2];

#define R32(o)		(*(volatile u32 *)(mm + (o)))
#define E32(o)		R32(0x20 + (o))		/* operational registers of EHCI */

static u32 cfg_read(unsigned devfn,unsigned reg) {
	outpd(0xCF8,0x80000000UL | ((u32)devfn << 8) | (reg & 0xFC));
	return inpd(0xCFC);
}

static void cfg_write(unsigned devfn,unsigned reg,u32 v) {
	outpd(0xCF8,0x80000000UL | ((u32)devfn << 8) | (reg & 0xFC));
	outpd(0xCFC,v);
}

static u32 ticks(void) { return *((volatile u32 *)0x46C); } /* 55 ms */
static void wait_ticks(u32 n) { u32 t = ticks(); while (ticks() - t < n); }

static void check(const char *what,u32 got,u32 want) {
	fprintf(lg,"%-44s %08lxh%s\n",what,got,got == want ? "" : "  WRONG");
	if (got != want) { fprintf(lg,"%-44s %08lxh\n","  expected",want); ok = 0; }
}

static void *dos_alloc(u32 bytes,u32 align) {
	union REGS r;
	memset(&r,0,sizeof(r));
	r.w.ax = 0x100; r.w.bx = (u16)((bytes + align + 15u) >> 4);
	int386(0x31,&r,&r);
	if (r.w.cflag) return NULL;
	return (void *)((((u32)r.w.ax << 4) + align - 1u) & ~(align - 1u));
}

static void __interrupt __far irq_handler(void) {
	u32 is;
	if (ohci) {
		is = R32(0x0C) & R32(0x10) & 0x7F;
		if (is) R32(0x0C) = is;
	}
	else if (ehci) {
		is = E32(0x04) & E32(0x08) & 0x3F;
		if (is) E32(0x04) = is;
	}
	else if (xhci) {
		is = E32(0x04) & 0x08;
		if (is) { E32(0x04) = 0x08; R32(0x820) = 3; is = 3; }
	}
	else {
		is = inpw(io + 2) & 0x1F;
		if (is) outpw(io + 2,(u16)is);
	}
	seen |= is;
	if (is) irqs++;
	else other_irqs++;
	if (irq_line >= 8) outp(0xA0,0x20);
	outp(0x20,0x20);
}

/* ---- one transfer. dir: 0 = out, 1 = in, setup: control transfer ---- */

static u32 done_bytes;

static int ohci_xfer(unsigned addr,unsigned ep,int dir,const u8 *setup,u8 *mem,u32 len) {
	volatile u32 *ed = (volatile u32 *)lists, *td = (volatile u32 *)(lists + 0x100);
	const unsigned head = setup ? 0x20 : 0x28;
	u32 at = 0, t0, n;
	unsigned i = 0, r = OK;

#define TD(flags,p,l,more) { td[i * 4] = 0xF0000000UL | (flags); td[i * 4 + 1] = (l) ? (u32)(p) : 0; \
	td[i * 4 + 2] = (u32)(td + i * 4 + 4); td[i * 4 + 3] = (l) ? (u32)(p) + (l) - 1u : 0; i++; }
	if (setup) {
		memcpy(wrap + 0x100,setup,8);
		TD(0x02E00000UL,wrap + 0x100,8,1)
		if (len) TD(0x03E40000UL | (dir ? 0x100000UL : 0x80000UL),mem,len,1)
		TD(0x03000000UL | (len && dir ? 0x80000UL : 0x100000UL),0,0,0)
	}
	else for (at = 0; at < len || (len == 0 && at == 0); at += n) {
		n = len - at < 4096u ? len - at : 4096u;
		TD((at + n >= len ? 0x40000UL : 0xE00000UL) | (dir ? 0x100000UL : 0x80000UL),mem + at,n,at + n < len)
		if (len == 0) break;
	}
	ed[0] = addr | ((u32)ep << 7) | (64UL << 16);
	ed[1] = (u32)(td + i * 4);
	ed[2] = (u32)td | (!setup && toggles[addr][ep][dir] ? 2 : 0);
	ed[3] = 0;
	seen = 0;
	R32(head) = (u32)ed;
	R32(0x08) = setup ? 2 : 4;
	R32(0x04) |= setup ? 0x10UL : 0x20UL;
	for (t0 = ticks(); !(ed[2] & 1) && (ed[2] & ~15UL) != ed[1];) if (ticks() - t0 > 90) { r = TIMEOUT; break; }
	if (r == OK) { /* the interrupt with the done queue comes later */
		for (t0 = ticks(); !(seen & 2) && ticks() - t0 < 4;);
		if (!(seen & 2)) { fprintf(lg,"no done queue interrupt  WRONG\n"); ok = 0; }
	}
	R32(0x04) &= ~0x30UL;
	t0 = R32(0x3C); while (R32(0x3C) == t0);
	if (ed[2] & 1) {
		volatile u32 *f = td;
		while ((u32)(f + 4) < (ed[2] & ~15UL) || (f[0] >> 28) == 0) { if ((f[0] >> 28) != 0) break; f += 4; }
		n = f[0] >> 28;
		r = n == 4 ? STALL : (n == 5 ? NOANSWER : 16 + (int)n);
	}
	if (!setup) toggles[addr][ep][dir] = (ed[2] & 2) ? 1 : 0;
	/* what is left of the buffers */
	done_bytes = 0;
	for (n = 0; n < i; n++) {
		u32 start = setup ? (u32)(n == 0 ? wrap + 0x100 : mem) : (u32)mem + n * 4096u, all, left;
		if (td[n * 4 + 3] == 0 || (setup && n == 0)) continue;
		all = td[n * 4 + 3] - start + 1u;
		left = td[n * 4 + 1] ? td[n * 4 + 3] - td[n * 4 + 1] + 1u : 0;
		done_bytes += all - left;
	}
	R32(head) = 0; R32(head + 4) = 0;
	return r;
}

static int uhci_xfer(unsigned addr,unsigned ep,int dir,const u8 *setup,u8 *mem,u32 len) {
	volatile u32 *qh = (volatile u32 *)lists, *td = (volatile u32 *)(lists + 0x100);
	u32 at, n, t0;
	unsigned i = 0, t = setup ? 0 : toggles[addr][ep][dir], r = OK, k;
	const u32 to = ((u32)ep << 15) | ((u32)addr << 8);

#define UTD(pid,p,l,tog,spd) { td[i * 8] = (u32)(td + i * 8 + 8) | 4; td[i * 8 + 1] = 0x18800000UL | (spd); \
	td[i * 8 + 2] = ((((l) - 1UL) & 0x7FF) << 21) | ((u32)(tog) << 19) | to | (pid); td[i * 8 + 3] = (u32)(p); i++; }
	if (setup) {
		memcpy(wrap + 0x100,setup,8);
		UTD(0x2D,wrap + 0x100,8,0,0)
		t = 1;
	}
	for (at = 0; at < len; at += n) {
		n = len - at < 64u ? len - at : 64u;
		UTD(dir ? 0x69 : 0xE1,mem + at,n,t,dir ? 0x20000000UL : 0)
		t ^= 1;
	}
	if (setup) UTD(len && dir ? 0xE1 : 0x69,0,0,1,0)
	td[(i - 1) * 8] = 1;
	td[(i - 1) * 8 + 1] |= 0x01000000UL;
	seen = 0;
	qh[0] = (u32)qh | 2;	/* round and round */
	qh[1] = (u32)td;
again:
	for (t0 = ticks(); !(qh[1] & 1) && (((volatile u32 *)(qh[1] & ~15UL))[1] & 0x00800000UL);) if (ticks() - t0 > 90) { r = TIMEOUT; break; }
	if (r == OK && !(qh[1] & 1)) {
		volatile u32 *f = (volatile u32 *)(qh[1] & ~15UL);
		if (f[1] & 0x00400000UL) r = (f[1] & 0x00040000UL) ? NOANSWER : STALL;
		else if (setup && f != td + (i - 1) * 8) {	/* a short packet: on to the status stage */
			seen = 0;
			qh[1] = (u32)(td + (i - 1) * 8);
			goto again;
		}
	}
	if (r != TIMEOUT) {
		for (t0 = ticks(); !(seen & 3) && ticks() - t0 < 4;);
		if (!(seen & 3)) { fprintf(lg,"no interrupt  WRONG\n"); ok = 0; }
	}
	qh[1] = 1;
	t0 = inpw(io + 6); while (inpw(io + 6) == t0);
	qh[0] = 1;
	done_bytes = 0;
	t = toggles[addr][ep][dir];
	for (k = setup ? 1 : 0; k < i - (setup ? 1 : 0); k++) {
		if (td[k * 8 + 1] & 0x00C00000UL) break;
		done_bytes += (td[k * 8 + 1] + 1u) & 0x7FF;
		t ^= 1;
		if (dir && ((td[k * 8 + 1] + 1u) & 0x7FF) < ((td[k * 8 + 2] >> 21) + 1u)) break;
	}
	if (!setup) toggles[addr][ep][dir] = (u8)t;
	return r;
}

/* The ring has a queue head that is always there, and this one goes behind it. The endpoint of the tablet is in the periodic
 * schedule */
static int ehci_xfer(unsigned addr,unsigned ep,int dir,const u8 *setup,u8 *mem,u32 len) {
	volatile u32 *head = (volatile u32 *)lists, *qh = head + 16, *td = (volatile u32 *)(lists + 0x100), *last;
	const int periodic = !setup && addr == 4;
	u32 at, n, t0;
	unsigned i = 0, k, r = OK;

	/* pid: 0 out, 1 in, 2 setup. The one behind the last is not active, short packets of the bulk endpoint go there */
#define ETD(pid,p,l,tog,ioc) { td[i * 8] = (u32)(td + i * 8 + 8); td[i * 8 + 1] = 1; \
	td[i * 8 + 2] = ((u32)(tog) << 31) | ((u32)(l) << 16) | ((ioc) ? 0x8000UL : 0) | 0xC80UL | ((u32)(pid) << 8); \
	td[i * 8 + 3] = (u32)(p); for (k = 1; k < 5; k++) td[i * 8 + 3 + k] = ((u32)(p) & ~0xFFFUL) + k * 4096UL; i++; }
	if (setup) {
		memcpy(wrap + 0x100,setup,8);
		ETD(2,wrap + 0x100,8,0,0)
		if (len) ETD(dir,mem,len,1,0)
		ETD(len && dir ? 0 : 1,0,0,1,1)
		if (len) td[8 + 1] = (u32)(td + 16);
	}
	else for (at = 0; at < len; at += n) {
		n = len - at < 16384u ? len - at : 16384u;
		ETD(dir,mem + at,n,0,at + n >= len)
	}
	last = td + (i - 1) * 8;
	td[i * 8] = 1; td[i * 8 + 1] = 1; td[i * 8 + 2] = 0;
	if (!setup) for (k = 0; k < i; k++) td[k * 8 + 1] = (u32)(td + i * 8);

	for (k = 0; k < 12; k++) qh[k] = 0;
	qh[1] = addr | ((u32)ep << 8) | 0x2000UL | (setup ? 0x4000UL : 0) | ((setup || periodic ? 64UL : 512UL) << 16) | (periodic ? 0 : 0x40000000UL);
	qh[2] = 0x40000000UL | (periodic ? 0x04 : 0);
	qh[4] = (u32)td; qh[5] = 1;
	qh[6] = !setup && toggles[addr][ep][dir] ? 0x80000000UL : 0;
	seen = 0;
	if (periodic) {
		qh[0] = 1;
		for (k = 0; k < 1024; k += 8) ((volatile u32 *)hcca)[k] = (u32)qh | 2;
	}
	else {
		qh[0] = (u32)head | 2;
		head[0] = (u32)qh | 2;
	}
	for (t0 = ticks(); !(qh[6] & 0x40) && (last[2] & 0x80);) {
		for (k = 0; !setup && k < i; k++) if (!(td[k * 8 + 2] & 0x80) && (td[k * 8 + 2] & 0x7FFF0000UL)) break;
		if (!setup && k < i) break;
		if (ticks() - t0 > 90) { r = TIMEOUT; break; }
	}
	if (r == OK) {
		for (t0 = ticks(); !(seen & 3) && ticks() - t0 < 4;);
		if (!(seen & 3)) { fprintf(lg,"no interrupt  WRONG\n"); ok = 0; }
	}
	if (periodic) {
		for (k = 0; k < 1024; k += 8) ((volatile u32 *)hcca)[k] = 1;
		t0 = E32(0x0C) >> 3; while (E32(0x0C) >> 3 == t0);
	}
	else {	/* out of the ring, and the doorbell */
		head[0] = (u32)head | 2;
		seen = 0;
		E32(0) |= 0x40;
		for (t0 = ticks(); !(seen & 0x20) && ticks() - t0 < 4;);
		if (!(seen & 0x20) || (E32(0) & 0x40)) { fprintf(lg,"no answer to the doorbell  WRONG\n"); ok = 0; }
	}
	if (qh[6] & 0x40) r = (qh[6] & 0x10) ? 16 : ((qh[6] & 0x08) ? NOANSWER : STALL);
	if (!setup) toggles[addr][ep][dir] = (u8)(qh[6] >> 31);
	done_bytes = 0;
	for (k = setup ? 1 : 0; k < i - (setup ? 1 : 0); k++) {
		n = setup ? len : (len - k * 16384UL < 16384UL ? len - k * 16384UL : 16384UL);
		if (!(td[k * 8 + 2] & 0x80)) done_bytes += n - ((td[k * 8 + 2] >> 16) & 0x7FFF);
	}
	return r;
}

/* ---- xHCI: hcca has the device context pointers, the event ring and its table, the input context and the command ring,
 * lists the contexts of 3 devices and a ring of 16 TRBs for each of their 3 endpoints ---- */

#define XT(p)		((volatile u32 *)(p))
#define X_ERST		(hcca + 0x200)
#define X_INPUT		(hcca + 0x240)
#define X_EVENTS	(hcca + 0x800)	/* 2 segments of 16 */
#define X_COMMANDS	(hcca + 0xC00)	/* 64 */
#define X_CONTEXT(s)	(lists + ((s) - 1) * 0x400)
#define X_RING(s,k)	(lists + 0x1000 + ((s) - 1) * 0x300 + (k) * 0x100)

static u32 x_cycle, x_event, x_ccycle, x_cmd, x_ports, x_fulls;
static u32 x_ev[4];
static unsigned x_slot[8], x_configured[8], x_fresh;	/* slot of an address, the one with address 0 */
static struct { unsigned at, cycle; } x_pos[4][3];
static int x_dataevent;

/* the next event that is not about a port, 0 = none came */
static int x_next(u32 most) {
	u32 t0 = ticks();
	for (;;) {
		volatile u32 *e = XT(X_EVENTS + x_event * 16);
		unsigned type, i;
		if ((e[3] & 1) != x_cycle) { if (ticks() - t0 > most) return 0; continue; }
		for (i = 0; i < 4; i++) x_ev[i] = e[i];
		if (++x_event == 32) { x_event = 0; x_cycle ^= 1; }
		R32(0x838) = (u32)(X_EVENTS + x_event * 16) | 8;
		type = (unsigned)(x_ev[3] >> 10) & 63;
		if (type == 34) x_ports |= 1UL << (x_ev[0] >> 24);
		else if (type == 37 && (x_ev[2] >> 24) == 21) x_fulls++;
		else return (int)type;
	}
}

static void x_queue(u32 d0,u32 d2,u32 d3) {
	volatile u32 *c = XT(X_COMMANDS + x_cmd * 16);
	c[0] = d0; c[1] = 0; c[2] = d2; c[3] = d3 | x_ccycle;
	if (++x_cmd == 63) {
		c += 4; c[0] = (u32)X_COMMANDS; c[1] = 0; c[2] = 0; c[3] = (6UL << 10) | 2 | x_ccycle;
		x_cmd = 0; x_ccycle ^= 1;
	}
}

/* a command, returns the completion code */
static unsigned x_command(u32 d0,unsigned type,unsigned slot,unsigned ep) {
	const u32 at = (u32)(X_COMMANDS + x_cmd * 16);
	int t;
	x_queue(d0,0,((u32)type << 10) | ((u32)ep << 16) | ((u32)slot << 24));
	R32(0xA00) = 0;
	while ((t = x_next(18)) != 0) {
		if (t == 33 && x_ev[0] == at) return (unsigned)(x_ev[2] >> 24);
		fprintf(lg,"event of type %d code %lu before a command is done  WRONG\n",t,x_ev[2] >> 24); ok = 0;
	}
	return 0;
}

static unsigned x_dci(unsigned k) { return k == 0 ? 1 : k + 2; }	/* control, 1 in, 2 out */

static void x_endpoint(volatile u32 *c,unsigned slot,unsigned k,unsigned type,unsigned packet,unsigned interval) {
	memset((void *)X_RING(slot,k),0,0x100);
	x_pos[slot][k].at = 0; x_pos[slot][k].cycle = 1;
	c[0] = (u32)interval << 16;
	c[1] = ((u32)packet << 16) | (type << 3) | 6;
	c[2] = (u32)X_RING(slot,k) | 1; c[3] = 0;
	c[4] = 1024;
}

/* a new device: a slot, and address 0 for it */
static void x_device(unsigned p) {
	volatile u32 *in = XT(X_INPUT);
	unsigned code = x_command(0,9,0,0);
	x_fresh = (unsigned)(x_ev[3] >> 24);
	check("Enable Slot",code,1);
	if (code != 1 || x_fresh > 3) { x_fresh = 0; ok = 0; return; }
	memset((void *)X_INPUT,0,0x440);
	memset(X_CONTEXT(x_fresh),0,0x400);
	((u32 *)hcca)[x_fresh * 2] = (u32)X_CONTEXT(x_fresh);
	in[1] = 3;
	in[8] = (1UL << 27) | ((p == 3 ? 3UL : 4UL) << 20);
	in[9] = (u32)(p == 3 ? 4 : p + 5) << 16;
	x_endpoint(in + 16,x_fresh,0,4,p == 3 ? 64 : 512,0);
	check("Address Device, only the slot",x_command((u32)X_INPUT | 0,11,x_fresh,0) == 1,1);
	check("  slot state: addressed",XT(X_CONTEXT(x_fresh))[3] >> 27,2);
}

static void x_put(unsigned slot,unsigned k,u32 d0,u32 d1,u32 d2,u32 d3) {
	volatile u32 *t = XT(X_RING(slot,k) + x_pos[slot][k].at * 16);
	t[0] = d0; t[1] = d1; t[2] = d2; t[3] = d3 | x_pos[slot][k].cycle;
	if (++x_pos[slot][k].at == 15) { /* chained: the link may be in the middle of a transfer */
		t += 4; t[0] = (u32)X_RING(slot,k); t[1] = 0; t[2] = 0;
		t[3] = (6UL << 10) | 2 | (d3 & 0x10) | x_pos[slot][k].cycle;
		x_pos[slot][k].at = 0; x_pos[slot][k].cycle ^= 1;
	}
}

static u32 x_here(unsigned slot,unsigned k) { return (u32)(X_RING(slot,k) + x_pos[slot][k].at * 16); }

static int xhci_xfer(unsigned addr,unsigned ep,int dir,const u8 *setup,u8 *mem,u32 len) {
	unsigned slot = addr ? x_slot[addr] : x_fresh, k = setup ? 0 : (ep == 1 ? 1 : 2), n = 0, i, code = 0, r = OK;
	const unsigned dci = x_dci(k);
	u32 part, at, last, trbs[16], bytes[16];
	int t, eventdata = 0;

	done_bytes = 0;
	if (slot == 0 || (!setup && !x_configured[slot])) return NOANSWER;
	if (addr == 0 && setup && setup[1] == 5) { /* the controller does this. It is not an ordinary request here */
		x_slot[setup[2]] = slot;
		x_fresh = 0;
		return OK;
	}
	seen = 0;
	if (setup) {
		x_put(slot,0,*(u32 *)setup,*(u32 *)(setup + 4),8,(2UL << 10) | 0x40 | (len ? (dir ? 3UL : 2UL) << 16 : 0));
		if (len) {
			trbs[n] = x_here(slot,0); bytes[n++] = len;
			x_put(slot,0,(u32)mem,0,len,(3UL << 10) | 4 | (dir ? 0x10000UL : 0));
		}
		last = x_here(slot,0);
		x_put(slot,0,0,0,0,(4UL << 10) | 0x20 | (len && dir ? 0 : 0x10000UL));
	}
	else {
		eventdata = dir && len >= 4096 && (x_dataevent ^= 1);
		for (at = 0; at < len; at += part) {
			part = 0x10000UL - (((u32)mem + at) & 0xFFFF);
			if (part > 0x3000) part = 0x3000;
			if (part > len - at) part = len - at;
			last = trbs[n] = x_here(slot,k); bytes[n++] = part;
			x_put(slot,k,(u32)mem + at,0,part,(1UL << 10) | (eventdata || at + part < len ? 0x10 : 0x20) | (dir && !eventdata ? 4 : 0));
		}
		if (eventdata) { last = x_here(slot,k); x_put(slot,k,0x12345678UL,0x9ABCDEF0UL,0,(7UL << 10) | 0x20); }
	}
	R32(0xA00 + slot * 4) = dci;
	done_bytes = len;
	for (;;) {
		if ((t = x_next(90)) == 0) { r = TIMEOUT; break; }
		if (t != 32 || (x_ev[3] >> 24) != slot || ((x_ev[3] >> 16) & 31) != dci) { fprintf(lg,"unexpected event %d  WRONG\n",t); ok = 0; continue; }
		code = (unsigned)(x_ev[2] >> 24);
		if (x_ev[3] & 4) {
			if (x_ev[0] != 0x12345678UL || x_ev[1] != 0x9ABCDEF0UL) { fprintf(lg,"event data  WRONG\n"); ok = 0; }
			done_bytes = x_ev[2] & 0xFFFFFF;
			break;
		}
		for (i = 0; i < n && trbs[i] != x_ev[0]; i++);
		if (code != 1 && i < n) { /* short, or an error: what was before it is there */
			done_bytes = bytes[i] - (x_ev[2] & 0xFFFFFF);
			while (i-- > 0) done_bytes += bytes[i];
		}
		if (code != 1 && code != 13) break;
		if (x_ev[0] == last) break;
	}
	if (r == OK) {
		for (at = ticks(); !(seen & 3) && ticks() - at < 4;);
		if (!(seen & 3)) { fprintf(lg,"no interrupt  WRONG\n"); ok = 0; }
	}
	if (r == OK && code != 1 && code != 13) {
		r = code == 6 ? STALL : (code == 4 ? NOANSWER : 16 + code);
		if ((XT(X_CONTEXT(slot) + dci * 32)[0] & 7) != 2) { fprintf(lg,"the endpoint is not halted  WRONG\n"); ok = 0; }
		if (x_command(0,14,slot,dci) != 1 || (XT(X_CONTEXT(slot) + dci * 32)[0] & 7) != 3) { fprintf(lg,"Reset Endpoint  WRONG\n"); ok = 0; }
		if (x_command(x_here(slot,k) | x_pos[slot][k].cycle,16,slot,dci) != 1) { fprintf(lg,"Set TR Dequeue Pointer  WRONG\n"); ok = 0; }
	}
	if (r == OK && setup && setup[0] == 0 && setup[1] == 9) { /* SET CONFIGURATION: the endpoints */
		volatile u32 *in = XT(X_INPUT);
		memset((void *)X_INPUT,0,0x440);
		in[1] = addr == 4 ? 0x9 : 0x19;
		for (i = 0; i < 3; i++) in[8 + i] = XT(X_CONTEXT(slot))[i];
		in[8] = (in[8] & 0x7FFFFFFUL) | ((addr == 4 ? 3UL : 4UL) << 27);
		x_endpoint(in + 32,slot,1,addr == 4 ? 7 : 6,addr == 4 ? 6 : 1024,addr == 4 ? 6 : 0);
		if (addr != 4) x_endpoint(in + 40,slot,2,2,1024,0);
		check("  Configure Endpoint",x_command((u32)X_INPUT,12,slot,0),1);
		check("  slot state: configured",XT(X_CONTEXT(slot))[3] >> 27,3);
		x_configured[slot] = 1;
	}
	return r;
}

static int xfer(unsigned addr,unsigned ep,int dir,const u8 *setup,void *mem,u32 len) {
	if (xhci) return xhci_xfer(addr,ep,dir,setup,(u8 *)mem,len);
	if (ehci) return ehci_xfer(addr,ep,dir,setup,(u8 *)mem,len);
	return ohci ? ohci_xfer(addr,ep,dir,setup,(u8 *)mem,len) : uhci_xfer(addr,ep,dir,setup,(u8 *)mem,len);
}

static int request(unsigned addr,u8 type,u8 req,u16 value,u16 index,u16 len,void *mem) {
	u8 s[8];
	s[0] = type; s[1] = req; *(u16 *)(s + 2) = value; *(u16 *)(s + 4) = index; *(u16 *)(s + 6) = len;
	return xfer(addr,0,type >> 7,s,mem,len);
}

/* a request with a short answer: result | answer << 8 */
static u32 ask(unsigned addr,u8 type,u8 req,u16 index,u16 len) {
	u32 r;
	memset(buf,0,4);
	r = (u32)request(addr,type,req,0,index,len,buf);
	return r | (*(u32 *)buf << 8);
}

/* ---- ports ---- */

static void enumerate(unsigned addr);
/* the number of the frame, 11 bits */
static u32 frame(void) { return xhci ? (R32(0x800) >> 3) & 0x7FF : ehci ? (E32(0x0C) >> 3) & 0x7FF : (ohci ? R32(0x3C) : inpw(io + 6)) & 0x7FF; }
/* the drives are on the USB 3.0 ports, the tablet on a USB 2.0 one */
#define XPORT(p)	R32(0x420 + ((p) == 3 ? 3 : (p) + 4) * 16)
static u32 port_get(unsigned p) { return xhci ? XPORT(p) : ehci ? E32(0x44 + p * 4) : ohci ? R32(0x54 + p * 4) : inpw(io + 0x10 + p * 2); }

static void port_reset(unsigned p) {
	u32 t = ticks();
	if (ohci) {
		check("port: connected, power, change",port_get(p),0x00010101UL);
		R32(0x54 + p * 4) = 0x10;
		check("  in reset",port_get(p),0x00010111UL);
		while (!(port_get(p) & 0x100000UL) && ticks() - t < 18);
		check("  enabled after the reset",port_get(p),0x00110103UL);
		R32(0x54 + p * 4) = 0x001F0000UL;
		check("  changes cleared",port_get(p),0x00000103UL);
	}
	else if (xhci) {
		check("port: connected, speed, change",port_get(p),p == 3 ? 0x20EE1UL : 0x21203UL);
		check("  an event for it",(x_ports >> (p == 3 ? 4 : p + 5)) & 1,1);
		x_ports &= ~(1UL << (p == 3 ? 4 : p + 5));
		XPORT(p) = 0x210;
		check("  in reset",port_get(p),p == 3 ? 0x20EF1UL : 0x21211UL);
		while ((port_get(p) & 0x10) && ticks() - t < 18);
		check("  enabled after the reset",port_get(p),p == 3 ? 0x220E03UL : 0x221203UL);
		XPORT(p) = 0xFE0200UL;
		check("  changes cleared",port_get(p),p == 3 ? 0xE03 : 0x1203);
		check("  no other event, as the change was not cleared",x_next(2) || ((x_ports >> (p == 3 ? 4 : p + 5)) & 1),0);
		if (x_slot[p + 1]) { check("  Disable Slot",x_command(0,10,x_slot[p + 1],0),1); x_configured[x_slot[p + 1]] = 0; x_slot[p + 1] = 0; }
		x_device(p);
	}
	else if (ehci) {
		check("port: connected, power, change",port_get(p),0x1803);
		E32(0x44 + p * 4) = 0x1100;
		check("  in reset",port_get(p),0x1103);
		wait_ticks(1);
		E32(0x44 + p * 4) = 0x1000;
		check("  enabled after the reset",port_get(p),0x1007);
		E32(0x44 + p * 4) = 0x1006;
		check("  changes cleared",port_get(p),0x1005);
	}
	else {
		check("port: connected, D+, change",port_get(p),0x0093);
		outpw(io + 0x10 + p * 2,0x0200);
		wait_ticks(1);
		check("  in reset",port_get(p),0x0293);
		outpw(io + 0x10 + p * 2,0x0000);
		outpw(io + 0x10 + p * 2,0x0006);
		check("  enabled after the reset",port_get(p),0x0095);
	}
}

/* ---- bulk-only transport ---- */

static u32 tag = 0x1234, residue;

static void clear_halt(unsigned addr,unsigned ep,int dir) {
	if (request(addr,0x02,1,0,(u16)(ep | (dir ? 0x80 : 0)),0,NULL) != OK) { fprintf(lg,"CLEAR FEATURE failed  WRONG\n"); ok = 0; }
	toggles[addr][ep][dir] = 0;
}

static int data_result;

/* returns the status of the status wrapper, 100 = something else is wrong */
static int command(unsigned addr,const u8 *cdb,unsigned cdblen,void *mem,u32 len,int dir) {
	int r;
	memset(wrap,0,31);
	*(u32 *)wrap = 0x43425355UL; *(u32 *)(wrap + 4) = ++tag; *(u32 *)(wrap + 8) = len;
	wrap[12] = dir ? 0x80 : 0; wrap[14] = (u8)cdblen; memcpy(wrap + 15,cdb,cdblen);
	if (xfer(addr,2,0,NULL,wrap,31) != OK) return 100;
	data_result = OK;
	if (len) {
		data_result = xfer(addr,dir ? 1 : 2,dir,NULL,mem,len);
		if (data_result == STALL) clear_halt(addr,dir ? 1 : 2,dir);
		else if (data_result != OK) return 101;
	}
	len = done_bytes;
	memset(wrap,0,13);
	r = xfer(addr,1,1,NULL,wrap,13);
	if (r == STALL) { clear_halt(addr,1,1); r = xfer(addr,1,1,NULL,wrap,13); }
	if (r != OK || done_bytes != 13 || *(u32 *)wrap != 0x53425355UL || *(u32 *)(wrap + 4) != tag) return 102;
	residue = *(u32 *)(wrap + 8);
	done_bytes = len;
	return wrap[12];
}

static u32 pattern(u32 sector,u32 dword) { return sector ^ (dword << 24); }

static int good(const void *mem,u32 sector,unsigned count,unsigned size) {
	const u32 *p = (const u32 *)mem;
	unsigned i, k;
	for (i = 0; i < count; i++) for (k = 0; k < size / 4u; k++, p++) if (*p != pattern(sector + i,k)) return 0;
	return 1;
}

static void fill(void *mem,u32 sector,unsigned count) {
	u32 *p = (u32 *)mem;
	unsigned i, k;
	for (i = 0; i < count; i++) for (k = 0; k < 128u; k++) *p++ = pattern(sector + i,k);
}

static int rw(unsigned addr,u8 op,u32 lba,unsigned blocks,unsigned size,void *mem) {
	u8 c[10] = { 0 };
	c[0] = op; c[2] = (u8)(lba >> 24); c[3] = (u8)(lba >> 16); c[4] = (u8)(lba >> 8); c[5] = (u8)lba;
	c[7] = (u8)(blocks >> 8); c[8] = (u8)blocks;
	return command(addr,c,10,mem,(u32)blocks * size,op == 0x28);
}

static u32 sense(unsigned addr) {
	static const u8 c[6] = { 0x03,0,0,0,18,0 };
	if (command(addr,c,6,buf,18,1) != 0) return 0xFFFFFFFFUL;
	return ((u32)(buf[2] & 15) << 16) | ((u32)buf[12] << 8) | buf[13];
}

static void cdrom(void);

/* the CD-ROM of the OHCI or EHCI controller is drive D, the one of the UHCI controller drive E */
static void hotplug(void) {
	char cmd[64];
	static const u8 tur[6] = { 0 };
	u32 t0;

	sprintf(cmd,"imgmount -u %c >NUL",first ? 'd' : 'e');
	seen = 0;
	system(cmd);
	for (t0 = ticks(); ticks() - t0 < 4;);
	check("unplugged: port 2",port_get(1),xhci ? 0x202A0UL : ehci ? 0x1002UL : (ohci ? 0x00030100UL : 0x008A));
	if (ohci) check("  interrupt",(R32(0x0C) >> 6) & 1,1);
	if (xhci) { x_next(2); check("  an event for it",(x_ports >> 6) & 1,1); x_ports &= ~(1UL << 6); }
	if (ehci) check("  port change in the status",(E32(0x04) >> 2) & 1,1);
	check("  a transfer to the drive",command(2,tur,6,NULL,0,0),100);
	if (ohci) { R32(0x58) = 0x001F0000UL; R32(0x0C) = 0x40; }
	else if (xhci) XPORT(1) = 0xFE0200UL;
	else if (ehci) { E32(0x48) = 0x1002; E32(0x04) = 0x04; }
	else outpw(io + 0x12,0x000A);
	check("  changes cleared",port_get(1),xhci ? 0x2A0 : ehci ? 0x1000 : (ohci ? 0x100 : 0x80));
	sprintf(cmd,"imgmount %c c:\\cd%c.iso -t iso -usb %c:2 >NUL",first ? 'd' : 'e',first ? '1' : '2',first ? '1' : '2');
	system(cmd);
	if (xhci) x_next(2);
	enumerate(2);
}

/* the drive without a drive letter: another disc is not another drive */
static void replace(void) {
	static const u8 tur[6] = { 0 };
	char cmd[64];
	unsigned i;
	u32 s = 0;

	sprintf(cmd,"imgmount -u %c >NUL",first ? 'd' : 'e');
	system(cmd);
	if (xhci) x_next(2);
	if (ohci) R32(0x58) = 0x001F0000UL;
	else if (xhci) XPORT(1) = 0xFE0200UL;
	else if (ehci) { E32(0x48) = 0x1002; E32(0x04) = 0x04; }
	else outpw(io + 0x12,0x000A);
	sprintf(cmd,"imgmount :usb:%c:2 c:\\cd1.iso -t iso >NUL",first ? '1' : '2');
	system(cmd);
	if (xhci) x_next(2);
	enumerate(2);
	cdrom();
	s = port_get(1);
	sprintf(cmd,"imgmount :usb:%c:2 c:\\other.iso -t iso -replace >NUL",first ? '1' : '2');
	system(cmd);
	check("replaced the disc: port 2 is as before",port_get(1),s);
	for (i = 0; i < 100 && command(2,tur,6,NULL,0,0) != 0; i++) {
		if (i == 0) s = sense(2); else sense(2);
		wait_ticks(1);
	}
	check("  the first sense was: medium changed",i > 0 ? s : 0,0x062800UL);
	check("  READ(10)",rw(2,0x28,300,1,2048,buf),0);
	check("  data of the new disc",*(u32 *)buf,0x5A5A5A5AUL);
	sprintf(cmd,"imgmount :usb:%c:2 c:\\cd1.iso -t iso -replace >NUL",first ? '1' : '2');
	system(cmd);
	cdrom();
}

static u32 rnd_state = 12345;
static u32 rnd(void) { rnd_state = rnd_state * 1103515245UL + 12345UL; return (rnd_state >> 8) & 0xFFFFFFUL; }

static void enumerate(unsigned addr) {
	unsigned n;
	port_reset(addr - 1u);
	check("first 8 bytes of the device descriptor",request(0,0x80,6,0x0100,0,8,buf),OK);
	check("  packet size of the control pipe",*(u32 *)(buf + 4),xhci ? 0x09000000UL : 0x40000000UL);
	check("SET ADDRESS",request(0,0x00,5,(u16)addr,0,0,NULL),OK);
	memset(buf,0,64);
	check("device descriptor, 64 bytes asked for",request(addr,0x80,6,0x0100,0,64,buf),OK);
	check("  length",done_bytes,18);
	check(xhci ? "  USB 3.0" : ehci ? "  USB 2.0" : "  USB 1.1",*(u32 *)buf,xhci ? 0x03000112UL : ehci ? 0x02000112UL : 0x01100112UL);
	check("nobody at address 0 any more",request(0,0x80,6,0x0100,0,8,buf),NOANSWER);
	check("configuration descriptor",request(addr,0x80,6,0x0200,0,255,buf),OK);
	check("  length",done_bytes,xhci ? 44 : 32);
	check("  class: storage, SCSI, bulk-only",(buf[14] | ((u32)buf[15] << 8) | ((u32)buf[16] << 16)),0x500608UL);
	check("  packet size of the bulk endpoints",*(u16 *)(buf + 22) | ((u32)*(u16 *)(buf + (xhci ? 35 : 29)) << 16),xhci ? 0x04000400UL : ehci ? 0x02000200UL : 0x00400040UL);
	check("string descriptor 2",request(addr,0x80,6,0x0302,0x0409,255,buf),OK);
	fprintf(lg,"  ");
	for (n = 2; n < buf[0]; n += 2) fputc(buf[n],lg);
	fputc('\n',lg);
	if (ehci) {
		check("device qualifier",request(addr,0x80,6,0x0600,0,10,buf),OK);
		check("  length, type, version",*(u32 *)buf,0x0200060AUL);
		check("configuration for the other speed",request(addr,0x80,6,0x0700,0,255,buf),OK);
		check("  type, packet size",buf[1] | ((u32)*(u16 *)(buf + 22) << 16),0x00400007UL);
	}
	else if (xhci) {
		check("BOS descriptor",request(addr,0x80,6,0x0F00,0,255,buf),OK);
		check("  length, capabilities",done_bytes | ((u32)buf[4] << 16),22 | (2UL << 16));
		check("SET SEL",request(addr,0x00,0x30,0,0,6,buf),OK);
		check("device qualifier: STALL",request(addr,0x80,6,0x0600,0,10,buf),STALL);
	}
	else check("device qualifier: STALL",request(addr,0x80,6,0x0600,0,10,buf),STALL);
	check("bulk endpoint before SET CONFIGURATION",xfer(addr,1,1,NULL,buf,13),NOANSWER);
	check("SET CONFIGURATION",request(addr,0x00,9,1,0,0,NULL),OK);
	check("GET CONFIGURATION",ask(addr,0x80,8,0,1),0x100);
	check("GET MAX LUN",ask(addr,0xA1,0xFE,0,1),0);
	check("SET FEATURE: halt the bulk in endpoint",request(addr,0x02,3,0,0x81,0,NULL),OK);
	check("  GET STATUS",ask(addr,0x82,0,0x81,2),0x100);
	check("  the endpoint",xfer(addr,1,1,NULL,buf,13),STALL);
	clear_halt(addr,1,1);
}

static void disk(void) {
	static const u8 inq[6] = { 0x12,0,0,0,36,0 }, inq96[6] = { 0x12,0,0,0,96,0 }, cap[10] = { 0x25 };
	static const u8 tur[6] = { 0 };
	u8 c[10];
	u32 total;

	check("INQUIRY",command(1,inq,6,buf,36,1),0);
	fprintf(lg,"  %.28s\n",buf + 8);
	check("  bytes, residue",done_bytes | (residue << 16),36);
	check("INQUIRY, the host wants 96 bytes",command(1,inq96,6,buf,96,1),0);
	check("  bytes, residue",done_bytes | (residue << 16),36 | (60UL << 16));
	check("READ CAPACITY",command(1,cap,10,buf,8,1),0);
	total = (((u32)buf[0] << 24) | ((u32)buf[1] << 16) | ((u32)buf[2] << 8) | buf[3]) + 1u;
	fprintf(lg,"  %lu sectors\n",total);
	check("TEST UNIT READY",command(1,tur,6,NULL,0,0),0);

	memset(buf,0,BUFSIZE);
	check("READ(10), 64 sectors",rw(1,0x28,1000,64,512,buf),0);
	check("  bytes",done_bytes,32768UL);
	check("  data",good(buf,1000,64,512),1);
	fill(buf,500000UL,40);
	check("WRITE(10), 40 sectors",rw(1,0x2A,3000,40,512,buf),0);
	check("  residue",residue,0);
	memset(buf,0,BUFSIZE);
	check("  read back, 42 sectors",rw(1,0x28,2999,42,512,buf),0);
	check("  data",good(buf,2999,1,512) && good(buf + 512,500000UL,40,512) && good(buf + 41 * 512,3040,1,512),1);

	check("read behind the end: command failed",rw(1,0x28,total,1,512,buf),1);
	check("  the endpoint halted, residue",(u32)data_result | (residue << 8),STALL | (512UL << 8));
	check("  sense: address out of range",sense(1),0x052100UL);
	check("write behind the end: command failed",rw(1,0x2A,total,8,512,buf),1);
	check("  residue",residue,4096);
	check("  sense",sense(1),0x052100UL);

	/* the host asks for less than the drive has: phase error, reset recovery */
	memset(c,0,10); c[0] = 0x28; c[4] = 4; c[8] = 2;
	check("2 sectors, but data for 1: phase error",command(1,c,10,buf,512,1),2);
	check("  reset recovery",request(1,0x21,0xFF,0,0,0,NULL),OK);
	clear_halt(1,1,1); clear_halt(1,2,0);
	check("a read, but the host wants to send",command(1,c,10,buf,1024,0),2);
	check("  reset recovery",request(1,0x21,0xFF,0,0,0,NULL),OK);
	clear_halt(1,1,1); clear_halt(1,2,0);
	memset(wrap,0x55,31);
	check("invalid command wrapper: accepted",xfer(1,2,0,NULL,wrap,31),OK);
	check("  bulk in",xfer(1,1,1,NULL,wrap,13),STALL);
	check("  bulk out",xfer(1,2,0,NULL,wrap,31),STALL);
	check("  reset recovery",request(1,0x21,0xFF,0,0,0,NULL),OK);
	clear_halt(1,1,1); clear_halt(1,2,0);
	check("  next command",rw(1,0x28,7000,8,512,buf),0);
	check("  data",good(buf,7000,8,512),1);
}

static void cdrom(void) {
	static const u8 tur[6] = { 0 }, inq[6] = { 0x12,0,0,0,36,0 };
	unsigned i;
	u32 s;
	check("CD-ROM: INQUIRY",command(2,inq,6,buf,36,1),0);
	check("  type, removable",buf[0] | ((u32)buf[1] << 8),0x8005);
	fprintf(lg,"  %.28s\n",buf + 8);
	for (i = 0; i < 100 && command(2,tur,6,NULL,0,0) != 0; i++) {
		s = sense(2);
		if (i < 3) fprintf(lg,"  not ready: %06lx\n",s);
		wait_ticks(1);
	}
	check("TEST UNIT READY",i < 100,1);
	check("READ(10), 16 blocks",rw(2,0x28,300,16,2048,buf),0);
	check("  data",good(buf,300,16,2048),1);
	check("READ(10) behind the end: command failed",rw(2,0x28,0x7F000000UL,1,2048,buf),1);
	check("  sense",sense(2),0x052100UL);
}

static void both(void) {
	u32 t0, bytes = 0, lba;
	unsigned bad = 0, n = 0;
	char name[] = "READ0.TXT";
	FILE *f;
	name[4] = first ? 'O' : 'U';
	if ((f = fopen(name,"w")) != NULL) fclose(f);	/* usbtest.py waits for it */
	for (t0 = ticks(); ticks() - t0 < 73 && bad < 3; n++) {
		if (n % 4 == 3) {
			lba = 20 + rnd() % 960;
			if (rw(2,0x28,lba,8,2048,buf) != 0 || !good(buf,lba,8,2048)) bad++;
			bytes += 16384;
		}
		else {
			lba = 4000 + rnd() % 100000UL;
			if (rw(1,0x28,lba,60,512,buf) != 0 || !good(buf,lba,60,512)) bad++;
			bytes += 30720;
		}
	}
	check("4 s of reads: errors",bad,0);
	t0 = bytes / 4015u; /* 73 ticks */
	fprintf(lg,"  %u commands, %lu KB/s\n",n,t0);
	if (t0 < 100 || (!ehci && !xhci && t0 > 1300) || ((ehci || xhci) && t0 < 2000)) { fprintf(lg,"  WRONG\n"); ok = 0; }
}

/* ---- the tablet, address 4 ---- */

static void integration(u32 reg,u32 v) {
	outp(0x2A,0); outpd(0x28,reg);
	outp(0x2A,0); outpd(0x29,v);
	outp(0x2A,1);
}

static void button(unsigned n,int down) { integration(0x804200UL,0x800UL | (down ? 0x80 : 0) | n); }

/* bytes of the PS/2 mouse since the last call. The keyboard controller holds them, IRQ 12 is off */
static unsigned ps2_bytes(void) {
	unsigned n = 0;
	u32 t = ticks();
	while (ticks() - t < 3) if ((inp(0x64) & 0x21) == 0x21) { inp(0x60); n++; }
	return n;
}

static void aux(u8 cmd) {
	while (inp(0x64) & 2);
	outp(0x64,0xD4);
	while (inp(0x64) & 2);
	outp(0x60,cmd);
	ps2_bytes();
}

/* waits for a report: buttons | position is valid << 8 | bytes << 16, or 0 */
static u32 report(void) {
	u16 x, y;
	memset(buf,0xEE,8);
	if (xfer(4,1,1,NULL,buf,6) != OK) return 0;
	x = *(u16 *)(buf + 1); y = *(u16 *)(buf + 3);
	return buf[0] | (x >= 1 && x <= 0x7FFF && y >= 1 && y <= 0x7FFF ? 0x100UL : 0) | (done_bytes << 16);
}

static void tablet(void) {
	unsigned m1 = inp(0x21), m2 = inp(0xA1), i;
	u32 t0;

	port_reset(3);
	check("tablet: first 8 bytes of the descriptor",request(0,0x80,6,0x0100,0,8,buf),OK);
	check("SET ADDRESS",request(0,0x00,5,4,0,0,NULL),OK);
	check("device descriptor",request(4,0x80,6,0x0100,0,18,buf),OK);
	check("configuration descriptor",request(4,0x80,6,0x0200,0,255,buf),OK);
	check("  length, total length",done_bytes | ((u32)buf[2] << 16),34 | (34UL << 16));
	check("  class: HID",buf[14] | ((u32)buf[15] << 8) | ((u32)buf[16] << 16),3);
	check("  HID descriptor",*(u16 *)(buf + 18),0x2109);
	i = *(u16 *)(buf + 25);
	check("  endpoint, type, size",buf[29] | ((u32)buf[30] << 8) | ((u32)buf[31] << 16),0x060381UL);
	check("report descriptor",request(4,0x81,6,0x2200,0,255,buf),OK);
	check("  length",done_bytes,i);
	check("  a mouse",*(u32 *)buf,0x02090105UL);
	check("  its last bytes",*(u16 *)(buf + i - 2),0xC0C0);
	check("boot protocol: STALL",request(4,0x21,11,0,0,0,NULL),STALL);

	/* interrupts off for IRQ 12 and the keyboard: this reads the mouse itself */
	outp(0x21,m1 | 2); outp(0xA1,m2 | 0x10);
	while (inp(0x64) & 2);
	outp(0x64,0xA8);
	aux(0xF4);
	button(0,1); check("PS/2 mouse before the tablet is used",ps2_bytes() >= 3,1);
	button(0,0); check("  released",ps2_bytes() >= 3,1);

	check("SET CONFIGURATION",request(4,0x00,9,1,0,0,NULL),OK);
	check("SET IDLE 40 ms",request(4,0x21,10,0x0A00,0,0,NULL),OK);
	check("  GET IDLE",ask(4,0xA1,2,0,1),0x0A00);
	t0 = frame();
	for (i = 0; i < 5; i++) if ((report() & 0xFF00FFUL) != 0x60000UL) break; /* it may not know a position yet */
	check("5 reports without a change",i,5);
	t0 = (frame() - t0) & 0x7FF;
	fprintf(lg,"  after %lu ms\n",t0);
	check("  about 200 ms",t0 >= 160 && t0 < 400,1);
	check("SET IDLE 0",request(4,0x21,10,0,0,0,NULL),OK);
	button(0,1); button(1,1); button(1,0); button(0,0);
	check("left pressed",report(),0x60101UL);
	check("  right pressed",report(),0x60103UL);
	check("  right released",report(),0x60101UL);
	check("  left released",report(),0x60100UL);
	check("  nothing for the PS/2 mouse",ps2_bytes(),0);
	button(2,1);
	check("middle pressed",report(),0x60104UL);
	check("  GET REPORT, no type: STALL",ask(4,0xA1,1,0,1),STALL);
	check("  GET REPORT, input",request(4,0xA1,1,0x0100,0,6,buf),OK);
	check("  its buttons",buf[0],4);
	button(2,0);
	check("  released",report(),0x60100UL);

	wait_ticks(45);
	button(0,1); check("PS/2 mouse, the tablet not used for 2.5 s",ps2_bytes() >= 3,1);
	button(0,0); check("  released",ps2_bytes() >= 3,1);
	aux(0xF5);
	outp(0x21,m1); outp(0xA1,m2);
	check("SET IDLE 200 ms",request(4,0x21,10,0x3200,0,0,NULL),OK);
}

static int controller(unsigned devfn) {
	union REGS r;
	u32 bar, t0, a, b;
	const unsigned reg = first ? 0x10 : 0x20;
	unsigned i;

	bar = cfg_read(devfn,reg);
	irq_line = (int)(cfg_read(devfn,0x3C) & 0xFF);
	fprintf(lg,"---- device %u: %s, registers at %08lxh, IRQ %d\n",devfn >> 3,xhci ? "xHCI" : ehci ? "EHCI" : (ohci ? "OHCI" : "UHCI"),bar,irq_line);
	check("interrupt pin",(cfg_read(devfn,0x3C) >> 8) & 0xFF,1);
	cfg_write(devfn,reg,0xFFFFFFFFUL);
	check("BAR size mask",cfg_read(devfn,reg),first ? 0xFFFFF000UL : 0x0000FFE1UL);
	cfg_write(devfn,reg,bar);
	memset(toggles,0,sizeof(toggles));
	memset(hcca,0,4096);
	irqs = other_irqs = 0;

	if (first) {
		memset(&r,0,sizeof(r));
		r.w.ax = 0x800; r.w.bx = (u16)(bar >> 16); r.w.cx = (u16)bar; r.w.si = 0; r.w.di = 0x1000;
		int386(0x31,&r,&r);
		if (r.w.cflag) { fprintf(lg,"cannot map the registers\n"); return 0; }
		mm = (volatile u8 *)(((u32)r.w.bx << 16) | r.w.cx);
	}
	if (xhci) {
		check("USB release",cfg_read(devfn,0x60) & 0xFF,0x30);
		check("xHCI version, capability length",R32(0),0x00960020UL);
		check("slots, interrupters, ports",R32(4),0x08000120UL);
		check("ports for USB 2.0",R32(0x608),0x0401); check("  and USB 3.0",R32(0x618),0x0405);
		E32(0) = 2;
		for (t0 = ticks(); (E32(0) & 2) && ticks() - t0 < 18;);
		check("after the reset: command",E32(0),0);
		check("  status: halted, a port changed",E32(4),0x11);
		x_event = x_cmd = x_ports = x_fulls = 0; x_cycle = x_ccycle = 1; x_fresh = 0;
		memset(x_slot,0,sizeof(x_slot)); memset(x_configured,0,sizeof(x_configured));
		((u32 *)X_ERST)[0] = (u32)X_EVENTS; ((u32 *)X_ERST)[2] = 16;
		((u32 *)X_ERST)[4] = (u32)X_EVENTS + 0x100; ((u32 *)X_ERST)[6] = 16;
		E32(0x38) = 8;
		E32(0x30) = (u32)hcca; E32(0x34) = 0;
		E32(0x18) = (u32)X_COMMANDS | 1; E32(0x1C) = 0;
		R32(0x828) = 2; R32(0x838) = (u32)X_EVENTS; R32(0x83C) = 0; R32(0x830) = (u32)X_ERST; R32(0x834) = 0;
		R32(0x824) = 0; R32(0x820) = 3;
		E32(4) = 0x18;
		E32(0) = 5;
		check("runs",E32(4) & 1,0);
		x_next(2);
		check("  events for ports 4, 5 and 6",x_ports,0x70);
		wait_ticks(1); t0 = frame(); wait_ticks(4); b = (frame() - t0) & 0x7FF;
		fprintf(lg,"%lu frames in 4 ticks\n",b);
		check("  about 220",b > 150 && b < 235,1);
		check("port 7: nothing there",R32(0x420 + 6 * 16),0x2A0);
		for (i = 0; i < 40; i++) x_queue(0,0,23UL << 10);
		R32(0xA00) = 0;
		wait_ticks(2);
		for (i = 0; x_next(2) == 33 && (x_ev[2] >> 24) == 1; i++);
		check("40 commands, and room for 31 events",i,40);
		check("  the event for a full ring",x_fulls > 0,1);
		R32(0x824) = 40000UL; /* 10 ms between interrupts */
		wait_ticks(1); t0 = ticks(); b = irqs;
		for (i = 0; ticks() - t0 < 4; i++) x_command(0,23,0,0);
		b = irqs - b;
		R32(0x824) = 0;
		fprintf(lg,"%u commands with %lu interrupts in 4 ticks\n",i,b);
		check("  at most one each 10 ms",b > 5 && b < 25 && i > b,1);
		check("a command for a slot that is not there",x_command(0,10,3,0),11);
		check("a command that does not exist",x_command(0,30,0,0),5);
	}
	else if (ehci) {
		volatile u32 *head = (volatile u32 *)lists;
		check("USB release, frame length",cfg_read(devfn,0x60) & 0xFFFF,0x2020);
		check("EHCI version, capability length",R32(0),0x01000020UL);
		check("ports, no companion controllers",R32(4),4);
		E32(0) = 2;
		for (t0 = ticks(); (E32(0) & 2) && ticks() - t0 < 18;);
		check("after the reset: command",E32(0),0x00080000UL);
		check("  status: halted",E32(4),0x1000);
		check("  a port is not this controller's yet",port_get(0),0x3000);
		for (i = 0; i < 1024; i++) ((u32 *)hcca)[i] = 1;
		for (i = 0; i < 12; i++) head[i] = 0;
		head[0] = (u32)head | 2; head[1] = 0xA000UL; head[2] = 0x40000000UL;
		head[4] = 1; head[5] = 1; head[6] = 0x40;
		E32(0x14) = (u32)hcca; E32(0x18) = (u32)lists; E32(0x0C) = 0;
		check("  frame list, ring",E32(0x14) == (u32)hcca && E32(0x18) == (u32)lists,1);
		E32(0x04) = 0x3F;
		E32(0x08) = 0x23;
		E32(0x00) = 0x00010031UL;
		E32(0x40) = 1;
		check("runs, both schedules",E32(0x04) & 0xF000,0xC000);
		check("  a port changed",E32(0x04) & 0x3F,0x04);
		E32(0x04) = 0x04;
		wait_ticks(1); t0 = frame(); wait_ticks(4); b = (frame() - t0) & 0x7FF;
		fprintf(lg,"%lu frames in 4 ticks\n",b);
		check("  about 220",b > 150 && b < 235,1);
		wait_ticks(16);
		check("  the frame list started again",E32(0x04) & 0x08,0x08);
		E32(0x04) = 0x08;
		check("port 3: nothing there",port_get(2),0x1000);
	}
	else if (ohci) {
		check("HcRevision",R32(0),0x10);
		R32(0x34) = 0x27782EDFUL;
		R32(0x08) = 1;
		for (t0 = ticks(); (R32(0x08) & 1) && ticks() - t0 < 18;);
		check("after the software reset: suspend",R32(0x04),0xC0);
		check("  HcFmInterval",R32(0x34),0x2EDF);
		check("  HcInterruptEnable",R32(0x10),0);
		ports_n = (int)(R32(0x48) & 0xFF);
		check("ports",(u32)ports_n,4);
		R32(0x18) = (u32)hcca; R32(0x34) = 0xA7782EDFUL; R32(0x40) = 0x2A2F;
		R32(0x20) = R32(0x28) = 0;
		R32(0x0C) = 0x7F;
		R32(0x10) = 0x80000002UL;
		R32(0x04) = 0x83;
		a = R32(0x38) & 0x3FFF;
		wait_ticks(1); t0 = R32(0x3C); wait_ticks(4); b = R32(0x3C) - t0;
		fprintf(lg,"%lu frames in 4 ticks\n",b);
		check("  about 220",b > 150 && b < 235,1);
		check("  frame number in the HCCA",*(volatile u16 *)(hcca + 0x80) - R32(0x3C) + 1u < 3u,1);
		check("  bit times left",a <= 0x2EDF && a > 0,1);
		check("port 3: nothing there",port_get(2),0x100);
	}
	else {
		io = (unsigned)(bar & 0xFFE0);
		outpw(io,2);
		for (t0 = ticks(); (inpw(io) & 2) && ticks() - t0 < 18;);
		check("after the controller reset: command",inpw(io),0);
		check("  status: halted",inpw(io + 2),0x20);
		check("  SOF, port 3",inp(io + 0x0C) | ((u32)inpw(io + 0x14) << 16),0x40);
		for (i = 0; i < 1024; i++) ((u32 *)hcca)[i] = (u32)lists | 2;
		((u32 *)lists)[0] = ((u32 *)lists)[1] = 1;
		outpd(io + 8,(u32)hcca);
		check("frame list address",inpd(io + 8),(u32)hcca);
		outpw(io + 6,0);
		outpw(io + 4,0x0F);
		outpw(io,0xC1);
		wait_ticks(1); t0 = inpw(io + 6); wait_ticks(4); b = (inpw(io + 6) - t0) & 0x7FF;
		fprintf(lg,"%lu frames in 4 ticks\n",b);
		check("  about 220",b > 150 && b < 235,1);
		check("  status: runs",inpw(io + 2),0);
		ports_n = 2;
	}
	enumerate(1);
	enumerate(2);
	fflush(lg);
	disk();
	fflush(lg);
	cdrom();
	fflush(lg);
	hotplug();
	cdrom();
	replace();
	fflush(lg);
	if (first) tablet();
	if (xhci) { /* a report that does not come: the endpoint is stopped, and goes on later */
		const unsigned slot = x_slot[4];
		u32 at = x_here(slot,1);
		int type;
		request(4,0x21,10,0,0,0,NULL);
		while (x_next(1));
		x_put(slot,1,(u32)buf,0,6,(1UL << 10) | 0x24);
		R32(0xA00 + slot * 4) = 3;
		while (x_next(2)) { at = x_here(slot,1); x_put(slot,1,(u32)buf,0,6,(1UL << 10) | 0x24); R32(0xA00 + slot * 4) = 3; }
		x_queue(0,0,(15UL << 10) | (3UL << 16) | ((u32)slot << 24));
		R32(0xA00) = 0;
		type = x_next(18);
		check("Stop Endpoint: a transfer event",type,32);
		check("  stopped, 6 bytes left",x_ev[2],(26UL << 24) | 6);
		check("  its TRB",x_ev[0],at);
		type = x_next(18);
		check("  then the end of the command",type == 33 && (x_ev[2] >> 24) == 1,1);
		check("  the context: stopped there",(XT(X_CONTEXT(slot) + 96)[0] & 7) == 3 && (XT(X_CONTEXT(slot) + 96)[2] & ~15UL) == at,1);
		check("  Set TR Dequeue Pointer",x_command(x_here(slot,1) | x_pos[slot][1].cycle,16,slot,3),1);
		check("SET IDLE 200 ms",request(4,0x21,10,0x3200,0,0,NULL),OK);
		check("  and it runs again",(report() & 0xFF0000UL),0x60000UL);
	}
	fflush(lg);
	both();
	if (first) check("the tablet keeps its idle rate",ask(4,0xA1,2,0,1),0x3200);
	if (ohci) {
		R32(0x58) = 4; check("suspend port 2",port_get(1),0x107);
		R32(0x58) = 8;
		for (t0 = ticks(); (port_get(1) & 4) && ticks() - t0 < 18;);
		check("  resumed",port_get(1),0x40103UL);
		R32(0x14) = 0xFFFFFFFFUL;
		R32(0x04) = 0;
		check("bus reset: the ports are off",port_get(0) & 0x103,0x101);
	}
	else if (xhci) {
		XPORT(1) = 0x10260UL; check("suspend port 2",port_get(1),0x1263);
		XPORT(1) = 0x10200UL; check("  resumed",port_get(1),0x401203UL);
		XPORT(1) = 0xFE0200UL;
		check("Reset Device",x_command(0,17,x_slot[2],0),1);
		check("  slot state: default",XT(X_CONTEXT(x_slot[2]))[3] >> 27,1);
		R32(0x820) = 1;
		E32(0) = 0;
		check("stopped",E32(4) & 1,1);
	}
	else if (ehci) {
		E32(0x48) = 0x1084; check("suspend port 2",port_get(1),0x1085);
		E32(0x48) = 0x10C4; check("  resume",port_get(1),0x10C5);
		E32(0x48) = 0x1004; check("  resumed",port_get(1),0x1005);
		E32(0x08) = 0;
		E32(0x00) &= ~1UL;
		for (t0 = ticks(); !(E32(0x04) & 0x1000) && ticks() - t0 < 18;);
		check("stopped",E32(0x04) & 0xF000,0x1000);
		E32(0x40) = 0; check("  the ports given back",port_get(1),0x3000);
	}
	else {
		outpw(io,0);
		check("stopped",inpw(io + 2) & 0x20,0x20);
		outpw(io + 4,0);
	}
	fprintf(lg,"%u interrupts, %u without a cause\n",irqs,other_irqs);
	if (irqs < 50 || other_irqs) { fprintf(lg,"  WRONG\n"); ok = 0; }
	return 1;
}

int main(void) {
	unsigned devfn, vec, m1, m2, found = 0;
	void (__interrupt __far *old)(void);

	lg = fopen("USBTEST.LOG","w");
	if (lg == NULL) return 2;
	hcca = (u8 *)dos_alloc(4096,4096);
	lists = (u8 *)dos_alloc(0x100 + (MAXTD + 1) * 32UL,4096);
	buf = (u8 *)dos_alloc(BUFSIZE,4096);
	wrap = (u8 *)dos_alloc(0x200,4096);
	if (!hcca || !lists || !buf || !wrap) { fprintf(lg,"out of memory\nFAILED\n"); fclose(lg); return 1; }

	for (devfn = 0; devfn < 256; devfn += 8) {
		const u32 cls = cfg_read(devfn,0x08) >> 8;
		if (cls != 0x0C0300UL && cls != 0x0C0310UL && cls != 0x0C0320UL && cls != 0x0C0330UL) continue;
		ohci = cls == 0x0C0310UL; ehci = cls == 0x0C0320UL; xhci = cls == 0x0C0330UL; first = ohci || ehci || xhci;
		irq_line = (int)(cfg_read(devfn,0x3C) & 0xFF);
		vec = irq_line < 8 ? 0x08 + irq_line : 0x70 + irq_line - 8;
		old = _dos_getvect(vec);
		m1 = inp(0x21); m2 = inp(0xA1);
		_disable();
		_dos_setvect(vec,irq_handler);
		if (irq_line >= 8) { outp(0xA1,m2 & ~(1u << (irq_line - 8))); outp(0x21,m1 & ~0x04u); }
		else outp(0x21,m1 & ~(1u << irq_line));
		_enable();
		if (controller(devfn)) found |= first ? 1 : 2;
		_disable();
		outp(0x21,m1); outp(0xA1,m2);
		_dos_setvect(vec,old);
		_enable();
	}
	check("controllers tested",found,3);
	fprintf(lg,ok ? "PASSED\n" : "FAILED\n");
	fclose(lg);
	return ok ? 0 : 1;
}
