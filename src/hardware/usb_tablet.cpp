/*
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License along
 *  with this program; if not, write to the Free Software Foundation, Inc.,
 *  51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA.
 */

/* USB tablet: a HID pointing device with absolute coordinates, "tablet port" of [usb1] and [usb2]. The cursor of the guest
 * goes where the host's cursor is over the emulator window, without a driver or capturing the mouse, as with the tablets of
 * VirtualBox and QEMU. Windows (from 98 on) and Linux have a driver for it.
 *
 * It reports to the interrupt endpoint 1, 6 bytes: buttons, X and Y from 0 to 7FFFh, wheel. The coordinates are those of the
 * whole screen, whatever its resolution.
 *
 * The guest uses the tablet if it has set a configuration and its driver asks for reports. The mouse functions send the
 * events to the tablet then, and otherwise to the PS/2 mouse and the others (mouse.cpp, sdlmain.cpp). */

#include <string.h>
#include <algorithm>

#include "dosbox.h"
#include "logging.h"
#include "mem.h"
#include "pic.h"
#include "usb.h"
#include "video.h"

#define REPORT_SIZE		6u
#define REPORTS_MAX		32u		/* waiting for the guest */
#define POLL_TIMEOUT		2000.0		/* ms without being asked: no driver uses it (any more) */
#define COORD_MAX		32767

static const uint8_t report_descriptor[] = {
	0x05,0x01,		/* usage page: generic desktop */
	0x09,0x02,		/* usage: mouse */
	0xA1,0x01,		/* collection: application */
	0x09,0x01,		/*   usage: pointer */
	0xA1,0x00,		/*   collection: physical */
	0x05,0x09,		/*     usage page: buttons */
	0x19,0x01,0x29,0x03,	/*     1 to 3 */
	0x15,0x00,0x25,0x01,	/*     0 or 1 */
	0x95,0x03,0x75,0x01,	/*     3 fields of 1 bit */
	0x81,0x02,		/*     input: data, variable, absolute */
	0x95,0x01,0x75,0x05,	/*     1 field of 5 bits */
	0x81,0x03,		/*     input: constant */
	0x05,0x01,		/*     usage page: generic desktop */
	0x09,0x30,0x09,0x31,	/*     usage: X, Y */
	0x16,0x00,0x00,		/*     0 */
	0x26,0xFF,0x7F,		/*     to 32767 */
	0x36,0x00,0x00,		/*     physical: the same */
	0x46,0xFF,0x7F,
	0x95,0x02,0x75,0x10,	/*     2 fields of 16 bits */
	0x81,0x02,		/*     input: data, variable, absolute */
	0x09,0x38,		/*     usage: wheel */
	0x15,0x81,0x25,0x7F,	/*     -127 to 127 */
	0x35,0x00,0x45,0x00,	/*     no physical range */
	0x95,0x01,0x75,0x08,	/*     1 field of 8 bits */
	0x81,0x06,		/*     input: data, variable, relative */
	0xC0,0xC0
};

class USBTablet : public USBDevice {
public:
	USBTablet(unsigned int place_,USBSpeed speed_) : USBDevice(speed_),place(place_) { all[place / USB_MAX_PORTS] = this; }
	~USBTablet() { if (all[place / USB_MAX_PORTS] == this) all[place / USB_MAX_PORTS] = NULL; }

	uint8_t kind(void) const override { return KIND_TABLET; }
	void state(USBState &s) override;

	bool active(void) const { return configuration != 0 && asked && PIC_FullIndex() - last_asked < POLL_TIMEOUT; }
	void event(const uint8_t *report);

	static USBTablet *all[USB_MAX_CONTROLLERS];

protected:
	bool descriptor(uint8_t type,uint8_t index,std::vector<uint8_t> &d) override;
	bool request(const uint8_t setup[8],std::vector<uint8_t> &data) override;
	int in(unsigned int ep,uint8_t *data,size_t len) override;
	int out(unsigned int ep,const uint8_t *data,size_t len) override { (void)ep; (void)data; (void)len; return USB_NO_ANSWER; }
	void configured(void) override;

private:
	const unsigned int place;
	std::vector<uint8_t> reports;	/* for the guest, oldest first */
	uint8_t last[REPORT_SIZE] = {};	/* the last one it got */
	double last_sent = 0,last_asked = 0;
	bool asked = false;
	uint8_t idle = 0;		/* repeat an unchanged report after this time, 4 ms units, 0 = never */
};

USBTablet *USBTablet::all[USB_MAX_CONTROLLERS] = {};

extern unsigned int mouse_notify_mode;

/* the state of the host's mouse, for all tablets */
static double tablet_x = 0,tablet_y = 0;	/* 0 to 1 */
static bool tablet_placed = false;		/* the position is known */
static uint8_t tablet_buttons = 0;

/* never 0: the driver of Windows ignores a report of zeros, which would be the corner at the top left */
static uint16_t coordinate(double part) {
	return (uint16_t)(std::min)((std::max)((int)(part * (COORD_MAX + 1)),1),COORD_MAX);
}

static void make_report(uint8_t *r,int wheel) {
	r[0] = tablet_buttons;
	host_writew(r + 1,coordinate(tablet_x));
	host_writew(r + 3,coordinate(tablet_y));
	r[5] = (uint8_t)wheel;
}

USBDevice *USB_CreateTablet(unsigned int place,USBSpeed speed) {
	return new USBTablet(place,speed);
}

/* ---- the device ---- */

void USBTablet::configured(void) {
	reports.clear();
	asked = false;
	idle = 0;
	memset(last,0,sizeof(last));
}

bool USBTablet::descriptor(uint8_t type,uint8_t index,std::vector<uint8_t> &d) {
	static const uint8_t hid[] = { 9,0x21,0x11,0x01,0,1,0x22,(uint8_t)sizeof(report_descriptor),0 };

	const bool high = speed == USBSpeed::High;

	switch (type) {
		case 1:
			d = { 18,1,(uint8_t)(high ? 0x00 : 0x10),(uint8_t)(high ? 0x02 : 0x01),0,0,0,64,(uint8_t)USB_VENDOR,(uint8_t)(USB_VENDOR >> 8u),3,0,0x00,0x01,1,2,3,1 };
			return true;
		case 2:
		case 7:		/* the same for the other speed */
			if (index != 0 || (type == 7 && !high)) return false;
			d = { 9,type,34,0,1,1,0,0xC0,0,
				9,4,0,0,1,0x03,0x00,0x00,0 };		/* HID, not a boot device */
			d.insert(d.end(),hid,hid + sizeof(hid));
			/* interrupt, every 8 ms: 8, or 7 for 2^6 micro-frames of 125 us */
			d.insert(d.end(),{ 7,5,0x81,3,REPORT_SIZE,0,(uint8_t)(high && type == 2 ? 7 : 8) });
			return true;
		case 6:		/* device qualifier */
			if (!high) return false;
			d = { 10,6,0x00,0x02,0,0,0,64,1,0 };
			return true;
		case 3:
			if (index == 0) d = { 4,3,0x09,0x04 };
			else if (index == 1) string_descriptor("DOSBox-X",d);
			else if (index == 2) string_descriptor("USB tablet",d);
			else if (index == 3) string_descriptor(place < USB_MAX_PORTS ? "1" : "2",d);
			else return false;
			return true;
		case 0x21:
			d.assign(hid,hid + sizeof(hid));
			return true;
		case 0x22:
			d.assign(report_descriptor,report_descriptor + sizeof(report_descriptor));
			return true;
		default:
			return false;
	}
}

bool USBTablet::request(const uint8_t setup[8],std::vector<uint8_t> &data) {
	if (setup[0] == 0xA1 && setup[1] == 0x01 && setup[3] == 1) { /* GET REPORT, input */
		data.resize(REPORT_SIZE);
		make_report(data.data(),0);
		return true;
	}
	if (setup[0] == 0xA1 && setup[1] == 0x02) { /* GET IDLE */
		data.assign(1,idle);
		return true;
	}
	if (setup[0] == 0x21 && setup[1] == 0x0A) { /* SET IDLE */
		idle = setup[3];
		return true;
	}
	return false;
}

int USBTablet::in(unsigned int ep,uint8_t *data,size_t len) {
	if (ep != 1) return USB_NO_ANSWER;

	const double now = PIC_FullIndex();
	const bool first = !asked;
	last_asked = now;
	if (first) {
		/* a driver starts: the guest's cursor goes to the host's at once */
		asked = true;
		last_sent = now;
		reports.clear();
		if (tablet_placed) {
			reports.resize(REPORT_SIZE);
			make_report(reports.data(),0);
		}
		LOG_MSG("USB: the guest uses the tablet");
		GFX_TabletUsed();
	}

	if (!reports.empty()) {
		memcpy(last,reports.data(),REPORT_SIZE);
		reports.erase(reports.begin(),reports.begin() + REPORT_SIZE);
	}
	else if (idle != 0 && now - last_sent >= idle * 4.0) last[5] = 0; /* the wheel does not turn on */
	else return USB_NAK;
	last_sent = now;
	const size_t n = (std::min)(len,(size_t)REPORT_SIZE);
	memcpy(data,last,n);
	return (int)n;
}

void USBTablet::event(const uint8_t *report) {
	if (!active()) return;
	/* a position that the guest has not seen yet is replaced by the next one, but no change of the buttons gets lost */
	const size_t count = reports.size() / REPORT_SIZE;
	const uint8_t *before = count >= 2 ? &reports[(count - 2) * REPORT_SIZE] : last;
	uint8_t *newest = count != 0 ? &reports[(count - 1) * REPORT_SIZE] : NULL;

	if (newest != NULL && (count >= REPORTS_MAX || (newest[0] == report[0] && newest[0] == before[0]))) {
		const int wheel = (int)(int8_t)newest[5] + (int)(int8_t)report[5];
		memcpy(newest,report,REPORT_SIZE);
		newest[5] = (uint8_t)(std::min)((std::max)(wheel,-127),127);
	}
	else reports.insert(reports.end(),report,report + REPORT_SIZE);
}

void USBTablet::state(USBState &s) {
	USBDevice::state(s);
	s.vec(reports,REPORTS_MAX * REPORT_SIZE);
	s.raw(last,sizeof(last));
	s.num(last_sent,last_asked,asked,idle);
	if (reports.size() % REPORT_SIZE) s.fail();
}

/* ---- for the mouse functions ---- */

bool USB_TabletActive(void) {
	for (const USBTablet *t : USBTablet::all)
		if (t != NULL && t->active()) return true;
	return false;
}

static void tablet_event(int wheel) {
	uint8_t report[REPORT_SIZE];

	if (mouse_notify_mode != 0) return; /* see USB_TabletExclusive() */
	make_report(report,wheel);
	for (USBTablet *t : USBTablet::all)
		if (t != NULL) t->event(report);
}

void USB_TabletMoved(double x,double y) {
	tablet_x = (std::min)((std::max)(x,0.0),1.0);
	tablet_y = (std::min)((std::max)(y,0.0),1.0);
	tablet_placed = true;
	tablet_event(0);
}

void USB_TabletMovedBy(double dx,double dy) {
	if (dx != 0.0 || dy != 0.0) USB_TabletMoved(tablet_x + dx,tablet_y + dy);
}

void USB_TabletButton(unsigned int button,bool pressed) {
	const uint8_t bit = (uint8_t)(1u << button);

	if (button > 2 || ((tablet_buttons & bit) != 0) == pressed) return;
	tablet_buttons ^= bit;
	tablet_event(0);
}

void USB_TabletWheel(int up) {
	if (up != 0) tablet_event((std::min)((std::max)(up,-127),127));
}
