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

/* USB: the devices, and what the host controllers have in common (PCI, configuration, save states). See usb.h.
 *
 * Mass storage, bulk-only transport: the host sends a command block wrapper of 31 bytes (signature, tag, number of data
 * bytes, direction, unit, SCSI command) to the bulk out endpoint, moves the data, and reads a status wrapper of 13 bytes
 * (signature, tag, bytes that were not used, status) from the bulk in endpoint. If the drive has less data than the host
 * asked for, the data end with a short packet, or the endpoint halts. If the two do not agree at all, that is a phase
 * error, and the host resets the device. After an invalid command wrapper both endpoints stay halted until that reset. */

#include <assert.h>
#include <string.h>
#include <algorithm>
#include <string>

#include "dosbox.h"
#include "control.h"
#include "inout.h"
#include "logging.h"
#include "mem.h"
#include "paging.h"
#include "pic.h"
#include "pci_bus.h"
#include "setup.h"
#include "usb.h"

Bits RegisterPCIDevice(PCI_Device* device, Bits bus, Bits slot);

extern int bootdrive;
extern bool bootguest, bootvm, use_quick_reboot;

bool SaveState_IsLoading(void);

#define USB_PCI_SLOT		8		/* and the next one */
#define USB_MEM_SIZE		4096u
#define USB_IO_SIZE		32u

#define FIFO_LIMIT		65536u		/* a drive waits with more data */

/* requests */
#define REQ_GET_STATUS		0x00
#define REQ_CLEAR_FEATURE	0x01
#define REQ_SET_FEATURE		0x03
#define REQ_SET_ADDRESS		0x05
#define REQ_GET_DESCRIPTOR	0x06
#define REQ_GET_CONFIGURATION	0x08
#define REQ_SET_CONFIGURATION	0x09
#define REQ_GET_INTERFACE	0x0A
#define REQ_SET_INTERFACE	0x0B
#define REQ_SET_SEL		0x30	/* USB 3.0: exit latencies, delay */
#define REQ_SET_ISOCH_DELAY	0x31

/* ---- the default control pipe ---- */

void USBDevice::bus_reset(void) {
	address = new_address = 0;
	configuration = 0;
	halted_in = halted_out = 0;
	stage = Idle;
	control.clear();
	control_pos = 0;
	configured();
}

void USBDevice::state(USBState &s) {
	s.num(address,new_address,configuration,halted_in,halted_out,stage,control_pos);
	s.raw(setup,sizeof(setup));
	s.vec(control,65536);
	if (control_pos > control.size() || stage > Stalled) s.fail();
}

void USBDevice::string_descriptor(const char *text,std::vector<uint8_t> &d) {
	d.assign(2,0x03);
	for (;*text != 0;text++) {
		d.push_back((uint8_t)*text);
		d.push_back(0);
	}
	d[0] = (uint8_t)d.size();
}

bool USBDevice::standard(std::vector<uint8_t> &data) {
	const unsigned int recipient = setup[0] & 0x1Fu;
	const uint16_t value = host_readw(setup + 2),index = host_readw(setup + 4);
	const uint16_t bit = (uint16_t)(1u << (index & 15u));
	uint16_t &halted = (index & 0x80u) ? halted_in : halted_out;

	switch (setup[1]) {
		case REQ_GET_STATUS:
			data.assign(2,0);
			if (recipient == 0) data[0] = 0x01; /* self powered */
			else if (recipient == 2 && (halted & bit)) data[0] = 0x01;
			return true;
		case REQ_CLEAR_FEATURE:
		case REQ_SET_FEATURE:
			/* USB 3.0: power management of the device and its interface, without a function here */
			if (speed == USBSpeed::Super && ((recipient == 0 && value >= 48 && value <= 50) || (recipient == 1 && value == 0))) return true;
			if (recipient != 2 || value != 0) return false; /* only ENDPOINT_HALT */
			if (setup[1] == REQ_SET_FEATURE) halted |= bit;
			else halted &= (uint16_t)~bit;
			return true;
		case REQ_SET_ADDRESS:
			new_address = (uint8_t)(value & 0x7Fu);
			return true; /* it changes after the status stage */
		case REQ_GET_DESCRIPTOR:
			return descriptor((uint8_t)(value >> 8u),(uint8_t)value,data);
		case REQ_GET_CONFIGURATION:
			data.assign(1,configuration);
			return true;
		case REQ_SET_CONFIGURATION:
			if (value > 1) return false;
			configuration = (uint8_t)value;
			halted_in = halted_out = 0;
			configured();
			return true;
		case REQ_GET_INTERFACE:
			data.assign(1,0);
			return true;
		case REQ_SET_INTERFACE:
			if (value != 0) return false;
			halted_in = halted_out = 0;
			return true;
		case REQ_SET_SEL:
		case REQ_SET_ISOCH_DELAY:
			return speed == USBSpeed::Super;
		default:
			return false;
	}
}

void USBDevice::run_request(void) {
	const bool ok = (setup[0] & 0x60u) == 0 ? standard(control) : request(setup,control);
	const size_t most = host_readw(setup + 6);

	control_pos = 0;
	if (!ok) stage = Stalled;
	else if ((setup[0] & 0x80u) && most != 0) {
		if (control.size() > most) control.resize(most);
		stage = DataIn;
	}
	else stage = StatusIn;
}

int USBDevice::transaction(USBPid pid,unsigned int ep,uint8_t *data,size_t len) {
	if (ep != 0) {
		const uint16_t bit = (uint16_t)(1u << (ep & 15u));
		if (configuration == 0 || pid == USBPid::Setup) return USB_NO_ANSWER;
		if ((pid == USBPid::In ? halted_in : halted_out) & bit) return USB_STALL;
		return pid == USBPid::In ? in(ep,data,len) : out(ep,data,len);
	}

	if (pid == USBPid::Setup) {
		if (len != 8) return USB_NO_ANSWER;
		memcpy(setup,data,8);
		control.clear();
		control_pos = 0;
		if (!(setup[0] & 0x80u) && host_readw(setup + 6) != 0) stage = DataOut;
		else run_request();
		return 8;
	}
	if (stage == Stalled || stage == Idle) return USB_STALL;
	if (pid == USBPid::In) {
		if (stage == DataIn) {
			const size_t n = (std::min)(len,control.size() - control_pos);
			memcpy(data,control.data() + control_pos,n);
			control_pos += (uint32_t)n;
			return (int)n;
		}
		if (stage != StatusIn) return USB_STALL;
		if ((setup[0] & 0x7Fu) == 0 && setup[1] == REQ_SET_ADDRESS) address = new_address;
		stage = Idle;
		return 0;
	}
	if (stage == DataOut) {
		const size_t most = host_readw(setup + 6);
		control.insert(control.end(),data,data + (std::min)(len,most - control.size()));
		if (control.size() >= most) run_request();
		return (int)len;
	}
	if (stage != DataIn) return USB_STALL;
	stage = Idle; /* the status stage of a request with data for the host */
	return (int)len;
}

/* ---- mass storage ---- */

bool USBStorage::descriptor(uint8_t type,uint8_t index,std::vector<uint8_t> &d) {
	const bool cdrom = IDE_is_CDROM(IDE_USB_INDEX(place),false);
	const bool high = speed == USBSpeed::High,super = speed == USBSpeed::Super;
	const uint16_t version = super ? 0x0300 : (high ? 0x0200 : 0x0110);

	switch (type) {
		case 1: /* device */
			d = { 18,1,(uint8_t)version,(uint8_t)(version >> 8u),0,0,0,(uint8_t)(super ? 9 : 64), /* 9: 2^9 */
				(uint8_t)USB_VENDOR,(uint8_t)(USB_VENDOR >> 8u),(uint8_t)(cdrom ? 2 : 1),0,0x00,0x01,1,2,3,1 };
			return true;
		case 2: /* configuration, with the interface and its endpoints */
		case 7: { /* the same for the other speed */
			if (index != 0 || (type == 7 && !high)) return false;
			if (super) { /* packets of 1024 bytes, and a companion descriptor for each endpoint: bursts of 16 */
				d = { 9,2,44,0,1,1,0,0xC0,1,
					9,4,0,0,2,0x08,0x06,0x50,0,
					7,5,0x81,2,0x00,0x04,0, 6,0x30,15,0,0,0,
					7,5,0x02,2,0x00,0x04,0, 6,0x30,15,0,0,0 };
				return true;
			}
			const uint8_t packet = (high && type == 2) ? 0x02 : 0x00; /* 512 or 64 */
			const uint8_t low = packet ? 0x00 : 0x40;
			d = { 9,type,32,0,1,1,0,0xC0,1,
				9,4,0,0,2,0x08,0x06,0x50,0,	/* mass storage, SCSI, bulk-only */
				7,5,0x81,2,low,packet,0,
				7,5,0x02,2,low,packet,0 };
			return true;
		}
		case 3:
			if (index == 0) d = { 4,3,0x09,0x04 }; /* English */
			else if (index == 1) string_descriptor("DOSBox-X",d);
			else if (index == 2) string_descriptor(cdrom ? "USB CD-ROM drive" : "USB hard disk",d);
			else if (index == 3) {
				/* at least 12 digits, another one for each device */
				char serial[16];
				snprintf(serial,sizeof(serial),"D05B%04X%04X",cdrom ? 2u : 1u,place + 1u);
				string_descriptor(serial,d);
			}
			else return false;
			return true;
		case 6: /* device qualifier */
			if (!high) return false;
			d = { 10,6,0x00,0x02,0,0,0,64,1,0 };
			return true;
		case 15: /* what the device can do (BOS): USB 2.0 extension, USB 3.0 with 5 Gbit/s */
			if (!super) return false;
			d = { 5,15,22,0,2,
				7,16,2,0,0,0,0,
				10,16,3,0,0x0E,0x00,1,10,0xFF,0x00 }; /* exit latencies, us */
			return true;
		default:
			return false;
	}
}

bool USBStorage::request(const uint8_t setup[8],std::vector<uint8_t> &data) {
	if (setup[0] == 0xA1 && setup[1] == 0xFE) { /* GET MAX LUN */
		data.assign(1,0);
		return true;
	}
	if (setup[0] == 0x21 && setup[1] == 0xFF) { /* bulk-only mass storage reset. The endpoints stay halted */
		configured();
		return true;
	}
	return false;
}

void USBStorage::configured(void) {
	IDE_SCSI_Abort(USB_DRIVE_ID(place));
	phase = Command;
	drive_done = true;
	phase_error = false;
	fifo.clear();
	fifo_pos = 0;
}

void USBStorage::state(USBState &s) {
	USBDevice::state(s);
	s.num(phase,to_host,drive_done,phase_error,tag,expected,moved,used,fifo_pos);
	s.vec(fifo,0x2000000);
	if (fifo_pos > fifo.size() || phase > Broken) s.fail();
}

void USBStorage::command(const uint8_t *cbw) {
	uint8_t cdb[12] = {};

	memcpy(cdb,cbw + 15,(std::min)((size_t)(cbw[14] & 0x1Fu),sizeof(cdb)));
	tag = host_readd(cbw + 4);
	expected = host_readd(cbw + 8);
	to_host = (cbw[12] & 0x80u) != 0;
	moved = used = 0;
	fifo.clear();
	fifo_pos = 0;
	phase_error = drive_done = false;
	phase = expected != 0 ? Data : Status;
	IDE_SCSI_Command(USB_DRIVE_ID(place),cdb);
}

/* move data between the drive and the buffer, as far as it goes */
void USBStorage::pump(void) {
	const unsigned int id = USB_DRIVE_ID(place);

	while (!drive_done) {
		uint8_t *buffer;
		size_t len;
		const SCSIPhase p = IDE_SCSI_Phase(id,buffer,len);

		if (p == SCSIPhase::Busy) return;
		if (p == SCSIPhase::Status) {
			drive_done = true;
			return;
		}
		const size_t have = fifo.size() - fifo_pos;
		if ((p == SCSIPhase::DataIn) != to_host || expected == 0) phase_error = true;
		else if (p == SCSIPhase::DataIn) {
			if (have >= FIFO_LIMIT) return;
			const size_t room = (size_t)(expected - moved) - have;
			if (len > room) {
				phase_error = true;
				len = room;
			}
			fifo.insert(fifo.end(),buffer,buffer + len);
		}
		else if (have >= len) {
			memcpy(buffer,fifo.data() + fifo_pos,len);
			fifo_pos += (uint32_t)len;
			used += (uint32_t)len;
			if (fifo_pos == fifo.size()) {
				fifo.clear();
				fifo_pos = 0;
			}
		}
		else if (moved < expected) return;
		else phase_error = true;

		if (phase_error) {
			LOG(LOG_MISC,LOG_DEBUG)("USB: the drive and the host do not agree about the data of a command");
			IDE_SCSI_Abort(id);
			drive_done = true;
			return;
		}
		IDE_SCSI_DataDone(id);
	}
}

int USBStorage::in(unsigned int ep,uint8_t *data,size_t len) {
	if (ep != 1) return USB_NO_ANSWER;

	if (phase == Data && to_host) {
		pump();
		const size_t have = fifo.size() - fifo_pos;
		const size_t left = expected - moved;
		if (have == 0 && drive_done) {
			/* less than the host wanted */
			phase = Status;
			halted_in |= 1u << 1u;
			return USB_STALL;
		}
		if (have < (std::min)(len,left) && !drive_done) return USB_NAK;
		const size_t n = (std::min)((std::min)(have,left),len);
		memcpy(data,fifo.data() + fifo_pos,n);
		fifo_pos += (uint32_t)n;
		moved += (uint32_t)n;
		used += (uint32_t)n;
		if (fifo_pos == fifo.size() || fifo_pos >= FIFO_LIMIT) {
			fifo.erase(fifo.begin(),fifo.begin() + (std::ptrdiff_t)fifo_pos);
			fifo_pos = 0;
		}
		if (moved == expected || n < len) phase = Status;
		return (int)n;
	}
	if (phase == Status) {
		pump();
		if (!drive_done) return USB_NAK;
		uint8_t csw[13] = { 'U','S','B','S' };
		host_writed(csw + 4,tag);
		host_writed(csw + 8,expected - used);
		csw[12] = phase_error ? 2 : (IDE_SCSI_CheckCondition(USB_DRIVE_ID(place)) ? 1 : 0);
		if (len < sizeof(csw)) return USB_STALL;
		memcpy(data,csw,sizeof(csw));
		phase = Command;
		return (int)sizeof(csw);
	}
	return USB_NAK;
}

int USBStorage::out(unsigned int ep,const uint8_t *data,size_t len) {
	if (ep != 2) return USB_NO_ANSWER;

	if (phase == Command) {
		if (len == 31 && memcmp(data,"USBC",4) == 0 && (data[13] & 15u) == 0) command(data);
		else {
			LOG_MSG("USB: invalid command from the storage driver");
			phase = Broken;
			halted_in |= 1u << 1u;
			halted_out |= 1u << 2u;
		}
		return (int)len;
	}
	if (phase != Data || to_host) return USB_NAK;
	pump();
	if (!drive_done) {
		if (fifo.size() - fifo_pos >= FIFO_LIMIT) {
			uint8_t *buffer;
			size_t want;
			if (IDE_SCSI_Phase(USB_DRIVE_ID(place),buffer,want) == SCSIPhase::Busy) return USB_NAK;
		}
		if (fifo_pos >= FIFO_LIMIT) {
			fifo.erase(fifo.begin(),fifo.begin() + (std::ptrdiff_t)fifo_pos);
			fifo_pos = 0;
		}
		fifo.insert(fifo.end(),data,data + (std::min)(len,(size_t)(expected - moved)));
	}
	/* else the drive does not want them */
	moved += (uint32_t)(std::min)(len,(size_t)(expected - moved));
	if (moved == expected) phase = Status;
	pump();
	return (int)len;
}

/* ---- host controllers ---- */

static USBController *controllers[USB_MAX_CONTROLLERS] = {};
static class PCI_USB_Device *pci_devices_usb[USB_MAX_CONTROLLERS] = {};

static void USB_Event(Bitu val) {
	const unsigned int c = (unsigned int)(val >> 8u);
	if (c < USB_MAX_CONTROLLERS && controllers[c] != NULL) controllers[c]->event((unsigned int)(val & 0xFFu));
}

void USBController::schedule(unsigned int kind,double ms) {
	PIC_AddEvent(USB_Event,ms,((Bitu)index << 8u) | kind);
}

void USBController::unschedule(unsigned int kind) {
	PIC_RemoveSpecificEvents(USB_Event,((Bitu)index << 8u) | kind);
}

USBController::~USBController() {
	for (unsigned int k=0;k < KINDS;k++) unschedule(k);
	set_irq(false);
	for (unsigned int p=0;p < USB_MAX_PORTS;p++) delete device[p];
}

void USBController::set_irq(bool level) {
	if (!intx_enabled) level = false;
	if (level != irq_raised) {
		irq_raised = level;
		PIC_SetIRQLine(irq,PIC_LINE_USB1 + index,level);
	}
}

USBDevice *USBController::find(uint8_t address) const {
	for (unsigned int p=0;p < ports;p++)
		if (device[p] != NULL && device[p]->address == address && port_enabled(p)) return device[p];
	return NULL;
}

/* most of the data are at dword addresses */
void USBController::read_guest(uint32_t from,uint8_t *data,uint32_t n) {
	while (n != 0) {
		if ((from & 3u) == 0 && n >= 4u) {
			host_writed(data,physdev_readd(from));
			from += 4u;
			data += 4;
			n -= 4u;
		}
		else {
			*data++ = physdev_readb(from++);
			n--;
		}
	}
}

void USBController::write_guest(uint32_t to,const uint8_t *data,uint32_t n) {
	while (n != 0) {
		if ((to & 3u) == 0 && n >= 4u) {
			physdev_writed(to,host_readd(data));
			to += 4u;
			data += 4;
			n -= 4u;
		}
		else {
			physdev_writeb(to++,*data++);
			n--;
		}
	}
}

uint8_t USBController::kind_on(unsigned int port) const {
	if ((int)port == tablet_port) return USBDevice::KIND_TABLET;
	if (unplugged[port]) return USBDevice::KIND_NONE;
	return IDE_SCSI_Present(USB_DRIVE_ID(index * USB_MAX_PORTS + port)) ? USBDevice::KIND_STORAGE : USBDevice::KIND_NONE;
}

void USBController::plug(unsigned int port,uint8_t kind) {
	const unsigned int place = index * USB_MAX_PORTS + port;

	delete device[port];
	device[port] = NULL;
	if (kind == USBDevice::KIND_STORAGE) device[port] = new USBStorage(place,speed_of(kind));
	else if (kind == USBDevice::KIND_TABLET) device[port] = USB_CreateTablet(place,speed_of(kind));
}

void USBController::check_ports(void) {
	for (unsigned int p=0;p < ports;p++) {
		const uint8_t kind = kind_on(p);
		if (kind == (device[p] != NULL ? device[p]->kind() : (uint8_t)USBDevice::KIND_NONE)) continue;
		plug(p,kind);
		port_changed(p);
	}
}

void USBController::unplug_drive(unsigned int port,bool unplug) {
	const unsigned int id = USB_DRIVE_ID(index * USB_MAX_PORTS + port);

	if (port >= ports || unplugged[port] == unplug || !IDE_SCSI_Present(id)) return;
	if (unplug) IDE_SCSI_ResetDrive(id); /* it has no power any more: the command it works on ends */
	unplugged[port] = unplug;
	check_ports();
}

void USBController::TargetChanged(unsigned int id) {
	/* another drive that is attached to the port later is plugged in */
	const unsigned int port = (id - USB_DRIVE_ID(0)) % USB_MAX_PORTS;
	if (!IDE_SCSI_Present(id)) unplugged[port] = false;
	/* a save state attaches the images it was saved with, before it restores the ports */
	if (!SaveState_IsLoading()) check_ports();
}

void USBController::state_devices(USBState &s) {
	for (unsigned int p=0;p < ports;p++) {
		const uint8_t now = device[p] != NULL ? device[p]->kind() : (uint8_t)USBDevice::KIND_NONE;
		uint8_t kind = unplugged[p] ? (uint8_t)USBDevice::KIND_UNPLUGGED : now;
		s.num(kind);
		if (s.loading()) {
			if (kind > USBDevice::KIND_UNPLUGGED) s.fail();
			if (!s.good()) return;
			unplugged[p] = kind == USBDevice::KIND_UNPLUGGED && IDE_SCSI_Present(USB_DRIVE_ID(index * USB_MAX_PORTS + p));
			if (kind == USBDevice::KIND_UNPLUGGED) kind = USBDevice::KIND_NONE;
			if (kind != now) plug(p,kind);
		}
		if (device[p] != NULL) device[p]->state(s);
	}
}

/* ---- PCI ---- */

template <class T> static T part(uint32_t v,unsigned int reg) { return (T)(v >> ((reg & 3u) * 8u)); }

static uint32_t usb_read(unsigned int c,unsigned int reg,unsigned int len) {
	USBController *u = controllers[c];
	if (u == NULL) return 0xFFFFFFFFu;
	if ((reg & 3u) + len <= 4u) return part<uint32_t>(u->read(reg & ~3u),reg);
	uint32_t v = 0;
	for (unsigned int i=0;i < len;i++) v |= (part<uint32_t>(u->read((reg + i) & ~3u),reg + i) & 0xFFu) << (i * 8u);
	return v;
}

static void usb_write(unsigned int c,unsigned int reg,uint32_t v,unsigned int len) {
	USBController *u = controllers[c];
	const uint32_t mask = len >= 4 ? 0xFFFFFFFFu : ((1u << (len * 8u)) - 1u);
	if (u == NULL) return;
	if ((reg & 3u) + len <= 4u) {
		const unsigned int sh = (reg & 3u) * 8u;
		u->write(reg & ~3u,(v & mask) << sh,mask << sh);
	}
	else for (unsigned int i=0;i < len;i++) usb_write(c,reg + i,(v >> (i * 8u)) & 0xFFu,1);
}

class USB_PageHandler : public PageHandler {
public:
	explicit USB_PageHandler(unsigned int c_) : PageHandler(PFLAG_NOCODE),c(c_) {}
	uint8_t readb(PhysPt a) override { return (uint8_t)usb_read(c,a & (USB_MEM_SIZE - 1u),1); }
	uint16_t readw(PhysPt a) override { return (uint16_t)usb_read(c,a & (USB_MEM_SIZE - 1u),2); }
	uint32_t readd(PhysPt a) override { return usb_read(c,a & (USB_MEM_SIZE - 1u),4); }
	void writeb(PhysPt a,uint8_t v) override { usb_write(c,a & (USB_MEM_SIZE - 1u),v,1); }
	void writew(PhysPt a,uint16_t v) override { usb_write(c,a & (USB_MEM_SIZE - 1u),v,2); }
	void writed(PhysPt a,uint32_t v) override { usb_write(c,a & (USB_MEM_SIZE - 1u),v,4); }
private:
	const unsigned int c;
};

static USB_PageHandler usb_pages1(0),usb_pages2(1);

template <unsigned int c> static PageHandler *USB_MemCallout(MEM_CalloutObject &co,Bitu phys_page) {
	(void)co; (void)phys_page;
	return controllers[c] != NULL ? (c == 0 ? &usb_pages1 : &usb_pages2) : NULL;
}

class PCI_USB_Device : public PCI_Device {
public:
	PCI_USB_Device(unsigned int c_,uint16_t vendor,uint16_t dev,uint8_t interface_,uint8_t revision,uint8_t usb) :
		PCI_Device(vendor,dev),c(c_),io(interface_ == 0x00) {
		config[0x08] = revision;
		config[0x09] = interface_;		/* class 0C03xxh: serial bus, USB, 00h UHCI, 10h OHCI, 20h EHCI, 30h xHCI */
		config[0x0A] = 0x03;
		config[0x0B] = 0x0C;
		config[0x0E] = 0x00;			/* header type */
		host_writew(config_writemask+0x04,io ? 0x0405 : 0x0406);
		config_writemask[0x0C] = 0xFF;		/* cache line size, no function */
		config_writemask[0x0D] = 0xFF;		/* latency timer, no function */
		if (io) {
			config[0x20] = 0x01;
			host_writed(config_writemask+0x20,0xFFFFu & ~(USB_IO_SIZE - 1u));
			host_writew(config+0xC0,0x2000);	/* legacy support: only the PCI interrupt */
			host_writew(config_writemask+0xC0,0x20BF);
		}
		else host_writed(config_writemask+0x10,~(uint32_t)(USB_MEM_SIZE - 1u));
		host_writew(config+0x2C,0xD05B);	/* subsystem */
		host_writew(config+0x2E,0x0003);
		config_writemask[0x3C] = 0xFF;
		config[0x3D] = 0x01;			/* INTA# */
		if (usb != 0) config[0x60] = usb;	/* release of the USB specification */
		if (interface_ >= 0x20) {
			config[0x61] = 0x20;		/* frame length adjustment: 60000 bit times */
			config_writemask[0x61] = 0x3F;
		}
	}
	~PCI_USB_Device() {
		uninstall();
		if (mem_cb != MEM_Callout_t_none) MEM_FreeCallout(mem_cb);
		pci_devices_usb[c] = NULL;
	}

	/* as a BIOS leaves it */
	void BIOSConfigure(uint32_t base_,unsigned int irq) {
		host_writew(config+0x04,io ? 0x0005 : 0x0006); /* registers and bus master enabled */
		if (io) host_writed(config+0x20,base_ | 1u);
		else host_writed(config+0x10,base_);
		config[0x3C] = (uint8_t)irq;
		config_changed();
	}
	bool config_saved_elsewhere() const override { return true; } /* component "USB" */
	void config_write(uint8_t regnum,Bitu iolen,uint32_t value) override {
		PCI_Device::config_write(regnum,iolen,value);
		if (iolen == 1) config_changed();
	}
	void config_changed(void) {
		const uint32_t b = io ? (host_readd(config+0x20) & 0xFFE0u) : (host_readd(config+0x10) & ~(uint32_t)(USB_MEM_SIZE - 1u));
		const bool on = (config[0x04] & (io ? 0x01 : 0x02)) != 0 && controllers[c] != NULL;

		if (controllers[c] != NULL) {
			controllers[c]->bus_master = (config[0x04] & 0x04) != 0;
			controllers[c]->intx_enabled = (config[0x05] & 0x04) == 0;
			controllers[c]->update_irq();
		}
		if (b != base || on != enabled) {
			uninstall();
			base = b;
			enabled = on;
			install();
		}
	}
	void uninstall(void) {
		rd.Uninstall();
		wr.Uninstall();
		if (mem_cb != MEM_Callout_t_none) {
			MEM_CalloutObject *cb = MEM_GetCallout(mem_cb);
			if (cb != NULL) {
				cb->Uninstall();
				MEM_PutCallout(cb);
				PAGING_ClearTLB();
			}
		}
		enabled = false;
	}
private:
	void install(void) {
		if (!enabled || base == 0) return;
		if (io) {
			rd.Install(base,c == 0 ? io_read<0> : io_read<1>,IO_MB|IO_MW|IO_MD,USB_IO_SIZE);
			wr.Install(base,c == 0 ? io_write<0> : io_write<1>,IO_MB|IO_MW|IO_MD,USB_IO_SIZE);
			return;
		}
		if (mem_cb == MEM_Callout_t_none) mem_cb = MEM_AllocateCallout(MEM_TYPE_PCI);
		if (mem_cb == MEM_Callout_t_none) return;
		MEM_CalloutObject *cb = MEM_GetCallout(mem_cb);
		if (cb == NULL) return;
		cb->Install(base >> 12u,MEMMASK_Combine(MEMMASK_FULL,MEMMASK_Range(USB_MEM_SIZE >> 12u)),c == 0 ? USB_MemCallout<0> : USB_MemCallout<1>);
		MEM_PutCallout(cb);
		PAGING_ClearTLB();
	}
	template <unsigned int n> static Bitu io_read(Bitu port,Bitu len) { return usb_read(n,(unsigned int)port & (USB_IO_SIZE - 1u),(unsigned int)len); }
	template <unsigned int n> static void io_write(Bitu port,Bitu v,Bitu len) { usb_write(n,(unsigned int)port & (USB_IO_SIZE - 1u),(uint32_t)v,(unsigned int)len); }

	const unsigned int c;
	const bool io;			/* registers in I/O space */
	uint32_t base = 0;
	bool enabled = false;
	IO_ReadHandleObject rd;
	IO_WriteHandleObject wr;
	MEM_Callout_t mem_cb = MEM_Callout_t_none;
};

/* ---- configuration ---- */

bool USB_ControllerPresent(void) {
	for (unsigned int c=0;c < USB_MAX_CONTROLLERS;c++)
		if (controllers[c] != NULL) return true;
	return false;
}

int USB_ParsePort(const std::string &s) {
	if (s.size() != 3 || s[1] != ':') return -1;
	const unsigned int c = (unsigned int)(unsigned char)s[0] - '1',p = (unsigned int)(unsigned char)s[2] - '1';
	if (c >= USB_MAX_CONTROLLERS || controllers[c] == NULL || p >= controllers[c]->ports) return -1;
	return (int)(c * USB_MAX_PORTS + p);
}

bool USB_PortTaken(int place) {
	const unsigned int c = (unsigned int)place / USB_MAX_PORTS;
	return place >= 0 && c < USB_MAX_CONTROLLERS && controllers[c] != NULL && controllers[c]->tablet_port == place % USB_MAX_PORTS;
}

static USBController *controller_of(int place) {
	return place >= 0 && place < IDE_USB_CONTROLLERS ? controllers[place / USB_MAX_PORTS] : NULL;
}

void USB_UnplugDrive(int place,bool unplug) {
	USBController *u = controller_of(place);
	if (u != NULL) u->unplug_drive((unsigned int)place % USB_MAX_PORTS,unplug);
}

bool USB_DriveUnplugged(int place) {
	const USBController *u = controller_of(place);
	return u != NULL && u->unplugged[place % USB_MAX_PORTS];
}

bool USB_DriveInUse(int place) {
	const USBController *u = controller_of(place);
	const USBDevice *d = u != NULL ? u->device[place % USB_MAX_PORTS] : NULL;
	return d != NULL && d->is_configured();
}

extern unsigned int mouse_notify_mode;

bool USB_TabletExclusive(void) {
	/* the guest has the mouse driver for DOSBox-X's integration device, which needs the PS/2 mouse and ignores the others */
	if (mouse_notify_mode != 0) return false;
	if (!USB_TabletActive()) return false;
	for (unsigned int c=0;c < USB_MAX_CONTROLLERS;c++)
		if (controllers[c] != NULL && controllers[c]->tablet_port >= 0 && !controllers[c]->tablet_exclusive) return false;
	return true;
}

struct USBType {
	const char *name;
	const char *chip;
	USBController *(*create)(unsigned int index,unsigned int irq,unsigned int ports);
	unsigned int max_ports;
	uint16_t vendor,device;
	uint8_t interface_,revision,usb;
};

static const USBType usb_types[] = {
	{ "uhci","Intel PIIX4 (UHCI, USB 1.1)",USB_CreateUHCI,2,0x8086,0x7112,0x00,0x01,0x10 },
	{ "ohci","NEC uPD9210 (OHCI, USB 1.1)",USB_CreateOHCI,8,0x1033,0x0035,0x10,0x41,0x00 },
	{ "ehci","Intel 82801DB ICH4 (EHCI, USB 2.0)",USB_CreateEHCI,8,0x8086,0x24CD,0x20,0x01,0x20 },
	{ "xhci","NEC uPD720200 (xHCI, USB 3.0)",USB_CreateXHCI,8,0x1033,0x0194,0x30,0x03,0x30 },
};

static void USB_Destroy(unsigned int c) {
	if (controllers[c] == NULL) return;
	if (pci_devices_usb[c] != NULL) pci_devices_usb[c]->uninstall();
	IDE_USB_DestroyPorts(c);
	delete controllers[c];
	controllers[c] = NULL;
}

/* like the IDE and SCSI controllers: set up again at a reset, but a guest system that is booted or reboots keeps its drives */
static void USB_OnReset(Section *sec) {
	static uint32_t base[USB_MAX_CONTROLLERS] = {};
	const bool keep = (bootguest || (use_quick_reboot && !bootvm)) && bootdrive >= 0;

	(void)sec;
	for (unsigned int c=0;c < USB_MAX_CONTROLLERS;c++) {
		if (keep) {
			if (controllers[c] == NULL) continue;
			controllers[c]->reset();
			/* the guest may have moved it */
			if (pci_devices_usb[c] != NULL) pci_devices_usb[c]->BIOSConfigure(base[c],controllers[c]->irq);
			continue;
		}
		USB_Destroy(c);

		Section_prop *section = static_cast<Section_prop*>(control->GetSection(c == 0 ? "usb1" : "usb2"));
		if (section == NULL) continue;
		const std::string name = section->Get_string("type");
		const USBType *type = NULL;
		for (const USBType &t : usb_types)
			if (name == t.name) type = &t;
		if (type == NULL) continue;
		if (IS_PC98_ARCH) {
			LOG_MSG("USB: the host controllers are not available in PC-98 mode");
			continue;
		}
		if (!has_pcibus_enable()) {
			LOG_MSG("USB: a host controller needs the PCI bus ([dosbox] enable pci bus=true)");
			continue;
		}
		if (type->interface_ == 0x00) {
			base[c] = (uint32_t)section->Get_hex("iobase") & 0xFFE0u;
			if (base[c] < 0x400u) base[c] = 0xD400u + c * USB_IO_SIZE;
		}
		else {
			base[c] = (uint32_t)section->Get_hex("membase") & ~(uint32_t)(USB_MEM_SIZE - 1u);
			if (base[c] < 0x1000000u) base[c] = 0xF0110000u + c * USB_MEM_SIZE;
			base[c] = MEM_DeviceBaseOutsideRAM("USB",base[c]);
		}
		const unsigned int irq = (unsigned int)section->Get_int("irq");
		const unsigned int ports = (std::min)((std::max)((unsigned int)section->Get_int("ports"),1u),type->max_ports);

		if (pci_devices_usb[c] == NULL) {
			PCI_USB_Device *d = new PCI_USB_Device(c,type->vendor,type->device,type->interface_,type->revision,type->usb);
			if (RegisterPCIDevice(d,0,USB_PCI_SLOT + (int)c) < 0) {
				delete d;
				continue;
			}
			pci_devices_usb[c] = d;
		}
		controllers[c] = type->create(c,irq,ports);
		const int tablet = section->Get_int("tablet port");
		if (tablet > (int)ports) LOG_MSG("USB: controller %u has no port %d for the tablet",c + 1u,tablet);
		else if (tablet > 0) controllers[c]->tablet_port = tablet - 1;
		controllers[c]->tablet_exclusive = section->Get_bool("tablet disables other mice");
		IDE_USB_CreatePorts(section,controllers[c],c,ports,tablet > 0 ? 1u << (tablet - 1) : 0u);
		controllers[c]->check_ports();
		controllers[c]->reset();
		pci_devices_usb[c]->BIOSConfigure(base[c],irq);
		LOG_MSG("USB: controller %u: %s with %u port%s at %s %Xh IRQ %u",c + 1u,type->chip,ports,ports == 1 ? "" : "s",
			type->interface_ == 0x00 ? "I/O" : "memory",(unsigned int)base[c],irq);
		if (controllers[c]->tablet_port >= 0) LOG_MSG("USB: tablet on port %u:%d",c + 1u,controllers[c]->tablet_port + 1);
	}
}

static void USB_ShutDown(Section *sec) {
	(void)sec;
	for (unsigned int c=0;c < USB_MAX_CONTROLLERS;c++) USB_Destroy(c);
}

void USB_Init() {
	AddExitFunction(AddExitFunctionFuncPair(USB_ShutDown),true);
	AddVMEventFunction(VM_EVENT_RESET,AddVMEventFunctionFuncPair(USB_OnReset));
}

/* ---- save states: the controllers and the devices. The drives are in the state of the IDE devices, the events and the
 * IRQ line in the PIC's, both are loaded before this one. ---- */

void *USB_Event_PIC_Event = (void*)((uintptr_t)USB_Event);

namespace {
class SerializeUSB : public SerializeGlobalPOD {
public:
	SerializeUSB() : SerializeGlobalPOD("USB") {}

	bool optional() const override { return true; }

private:
	static const uint8_t version = 1;

	/* what has to be the same to load the state */
	static void head(uint8_t h[6],unsigned int c) {
		memset(h,0,6);
		h[0] = version;
		if (controllers[c] == NULL || pci_devices_usb[c] == NULL) return;
		h[1] = (uint8_t)controllers[c]->ports;
		memcpy(h + 2,pci_devices_usb[c]->config + 0x08,2);
		memcpy(h + 4,pci_devices_usb[c]->config + 0x02,2);
	}

	void getBytes(std::ostream& stream) override {
		SerializeGlobalPOD::getBytes(stream);
		USBState s(stream);
		for (unsigned int c=0;c < USB_MAX_CONTROLLERS;c++) {
			uint8_t h[6];
			head(h,c);
			s.raw(h,sizeof(h));
			if (h[1] != 0) io(s,c);
		}
	}

	void setBytes(std::istream& stream) override {
		SerializeGlobalPOD::setBytes(stream);
		USBState s(stream);
		bool ok = true;
		for (unsigned int c=0;c < USB_MAX_CONTROLLERS;c++) {
			uint8_t h[6] = {},own[6];
			head(own,c);
			if (ok) {
				s.raw(h,sizeof(h));
				ok = s.good() && memcmp(h,own,sizeof(h)) == 0;
				if (!ok) LOG_MSG("USB: the save state is not from a machine with the same USB controllers. State not loaded");
			}
			if (controllers[c] == NULL) continue;
			if (ok) {
				io(s,c);
				ok = s.good();
				if (!ok) LOG_MSG("USB: the save state is damaged, the controllers are reset");
			}
			if (!ok) {
				controllers[c]->irq_raised = false;
				controllers[c]->reset();
			}
			PIC_RestoreIRQLine(controllers[c]->irq,PIC_LINE_USB1 + c,controllers[c]->irq_raised);
			pci_devices_usb[c]->config_changed();
			/* the drives may not be those of the state */
			controllers[c]->check_ports();
		}
		DOS_EnableDriveIDEMenuAll(); /* some may be unplugged now */
	}

	static void io(USBState &s,unsigned int c) {
		s.raw(pci_devices_usb[c]->config,256);
		s.num(controllers[c]->irq_raised);
		controllers[c]->state(s);
		controllers[c]->state_devices(s);
	}
} dummy_usb;
}
