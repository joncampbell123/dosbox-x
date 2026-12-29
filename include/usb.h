/*
 * USB host controller emulation
 *
 * Up to two host controllers ([usb1], [usb2]), each with a number of ports. usb.cpp has the ports, the PCI devices, the
 * configuration and the USB devices, the host controllers are in usb_uhci.cpp, usb_ohci.cpp, usb_ehci.cpp and
 * usb_xhci.cpp. A host controller goes through the lists the guest has in memory and does one transaction after another
 * with the devices: USBDevice::transaction() is a packet to or from an endpoint with its handshake.
 *
 * The CD-ROM drives and hard disks are the SCSI drives of ide.cpp (scsi.h), behind the mass storage class.
 */

#ifndef DOSBOX_USB_H
#define DOSBOX_USB_H

#include <stddef.h>
#include <stdint.h>
#include <istream>
#include <ostream>
#include <string>
#include <vector>

#include "ahci.h"
#include "scsi.h"

#define USB_MAX_CONTROLLERS	2
#define USB_MAX_PORTS		8

#define USB_VENDOR		0xD05Bu		/* not a registered one */

/* The place of a USB port (both count from 0 here) in the IDE drive functions (IDE_CDROM_Attach() and so on): the
 * controllers after the SATA ports, one drive each, always the master */
#define IDE_USB_FIRST		(IDE_SATA_FIRST + SATA_MAX_PORTS)
#define IDE_USB_CONTROLLERS	(USB_MAX_CONTROLLERS * USB_MAX_PORTS)
#define IDE_USB_INDEX(place)	((signed char)(IDE_USB_FIRST + (place)))
/* the ID of its drive in the IDE_SCSI_*() functions of scsi.h: after those of the SCSI bus */
#define USB_DRIVE_ID(place)	((unsigned int)(SCSI_MAX_TARGETS + (place)))

/* usb.cpp: is there a USB controller at all, and which place is "<controller>:<port>" of IMGMOUNT, both from 1.
 * -1 = there is no such port */
bool USB_ControllerPresent(void);
int USB_ParsePort(const std::string &s);
/* a device that is not a drive is on this port */
bool USB_PortTaken(int place);

/* The Drive menu: the user pulls the plug of the drive on this port, or puts it in again. The image stays mounted, and DOSBox-X
 * itself (a drive letter, INT 13h) still has it. In use: a driver of the guest has set the device up. */
void USB_UnplugDrive(int place,bool unplug);
bool USB_DriveUnplugged(int place);
bool USB_DriveInUse(int place);

/* usb_tablet.cpp: pointing device with absolute coordinates. Active: a driver of the guest uses it, it gets the mouse
 * events. Exclusive: and the PS/2 mouse and the others do not (usb.cpp).
 * x, y: 0 to 1, a part of the guest's screen. button: 0 left, 1 right, 2 middle */
bool USB_TabletActive(void);
bool USB_TabletExclusive(void);
void USB_TabletMoved(double x,double y);
void USB_TabletMovedBy(double dx,double dy);
void USB_TabletButton(unsigned int button,bool pressed);
void USB_TabletWheel(int up);
/* sdlmain.cpp: a driver starts to use it, the mouse need not be captured any more */
void GFX_TabletUsed(void);

/* ide.cpp */
/* not_a_drive: a bit for each port that has another device */
void IDE_USB_CreatePorts(class Section *settings,SCSIHost *host,unsigned int controller,unsigned int ports,unsigned int not_a_drive);
void IDE_USB_DestroyPorts(unsigned int controller);

/* a save state, both ways */
class USBState {
public:
	explicit USBState(std::ostream &s) : out(&s) {}
	explicit USBState(std::istream &s) : in(&s) {}

	bool loading() const { return in != NULL; }
	bool good() const { return in != NULL ? !in->fail() : !out->fail(); }
	void fail() { if (in != NULL) in->setstate(std::ios::failbit); }
	void raw(void *p,size_t n) {
		if (in != NULL) in->read(static_cast<char*>(p),(std::streamsize)n);
		else out->write(static_cast<const char*>(p),(std::streamsize)n);
	}
	void num() {}
	template <class T,class... R> void num(T &x,R&... rest) { raw(&x,sizeof(x)); num(rest...); }
	void num(bool &x) { flag(x); }
	template <class... R> void num(bool &x,R&... rest) { flag(x); num(rest...); }
	void vec(std::vector<uint8_t> &x,size_t most) {
		uint32_t n = (uint32_t)x.size();
		num(n);
		if (loading()) {
			if (!good() || n > most) { fail(); return; }
			x.resize(n);
		}
		if (n != 0) raw(x.data(),n);
	}
private:
	void flag(bool &x) {
		uint8_t b = x ? 1 : 0;
		raw(&b,1);
		x = b != 0;
	}
	std::istream *in = NULL;
	std::ostream *out = NULL;
};

enum class USBPid { Setup, In, Out };

/* 12 Mbit/s, 480, and 5000 */
enum class USBSpeed { Full, High, Super };

/* transaction(): what the device answers instead of a number of bytes */
enum { USB_NAK = -1, USB_STALL = -2, USB_NO_ANSWER = -3 };

#define USB_MAX_PACKET		1024u

/* A device on a port: the default control pipe with the standard requests. Data toggles are the host's business alone: no
 * packet gets lost here. */
class USBDevice {
public:
	explicit USBDevice(USBSpeed speed_) : speed(speed_) {}
	virtual ~USBDevice() {}

	/* Setup, Out: len bytes of data for the device. In: at most len bytes for the host, which is the packet size of the
	 * endpoint in the host's descriptors. Returns the number of bytes, or one of the above */
	int transaction(USBPid pid,unsigned int ep,uint8_t *data,size_t len);
	void bus_reset(void);
	virtual void state(USBState &s);

	enum : uint8_t { KIND_NONE = 0, KIND_STORAGE, KIND_TABLET, KIND_UNPLUGGED };	/* also in save states, the last one only there */
	virtual uint8_t kind(void) const = 0;

	bool is_configured(void) const { return configuration != 0; }

	const USBSpeed speed;
	uint8_t address = 0;

protected:
	/* index: of the descriptor of this type. False: there is none */
	virtual bool descriptor(uint8_t type,uint8_t index,std::vector<uint8_t> &d) = 0;
	/* class and vendor requests. data: sent by the host, or to be filled for it. False: STALL */
	virtual bool request(const uint8_t setup[8],std::vector<uint8_t> &data) = 0;
	/* the other endpoints, only after SET CONFIGURATION, and not if they are halted */
	virtual int in(unsigned int ep,uint8_t *data,size_t len) = 0;
	virtual int out(unsigned int ep,const uint8_t *data,size_t len) = 0;
	virtual void configured(void) {}	/* a new configuration, or a reset: start over */

	static void string_descriptor(const char *text,std::vector<uint8_t> &d);

	/* a bit for each endpoint that answers with STALL until CLEAR FEATURE */
	uint16_t halted_in = 0,halted_out = 0;
	uint8_t configuration = 0;

private:
	bool standard(std::vector<uint8_t> &data);
	void run_request(void);

	enum Stage : uint8_t { Idle, DataIn, DataOut, StatusIn, StatusOut, Stalled };
	uint8_t stage = Idle;
	uint8_t setup[8] = {};
	std::vector<uint8_t> control;
	uint32_t control_pos = 0;
	uint8_t new_address = 0;
};

class USBController;

/* CD-ROM drive or hard disk: mass storage class, SCSI commands, bulk-only transport */
class USBStorage : public USBDevice {
public:
	USBStorage(unsigned int place_,USBSpeed speed_) : USBDevice(speed_),place(place_) {}

	uint8_t kind(void) const override { return KIND_STORAGE; }
	void state(USBState &s) override;

protected:
	bool descriptor(uint8_t type,uint8_t index,std::vector<uint8_t> &d) override;
	bool request(const uint8_t setup[8],std::vector<uint8_t> &data) override;
	int in(unsigned int ep,uint8_t *data,size_t len) override;
	int out(unsigned int ep,const uint8_t *data,size_t len) override;
	void configured(void) override;

private:
	void command(const uint8_t *cbw);
	void pump(void);

	const unsigned int place;
	enum Phase : uint8_t { Command, Data, Status, Broken };
	uint8_t phase = Command;
	bool to_host = false;		/* the direction the host expects */
	bool drive_done = true;		/* the drive finished the command */
	bool phase_error = false;	/* the drive wants something else than the host */
	uint32_t tag = 0;
	uint32_t expected = 0;		/* bytes the host wants to move */
	uint32_t moved = 0;		/* bytes that went over the bus */
	uint32_t used = 0;		/* and those that were the drive's */
	std::vector<uint8_t> fifo;	/* between the bus and the drive */
	uint32_t fifo_pos = 0;
};

/* a host controller */
class USBController : public SCSIHost {
public:
	USBController(unsigned int index_,unsigned int irq_,unsigned int ports_) : index(index_),irq(irq_),ports(ports_) {}
	virtual ~USBController();

	/* the drives: nothing to do when one is ready, the guest's driver asks again and again */
	void TargetReady(unsigned int id) override { (void)id; }
	void TargetChanged(unsigned int id) override;

	virtual USBSpeed speed_of(uint8_t kind) const { (void)kind; return USBSpeed::Full; }	/* of a device of this kind */
	virtual void reset(void) = 0;			/* power on: all registers */
	virtual uint32_t read(unsigned int reg) = 0;	/* 32-bit registers */
	virtual void write(unsigned int reg,uint32_t v,uint32_t mask) = 0;
	virtual void event(unsigned int kind) = 0;
	virtual void state(USBState &s) = 0;
	virtual void port_changed(unsigned int port) = 0;	/* a device came or went */
	virtual void update_irq(void) = 0;

	void check_ports(void);				/* are the devices those of the drives */
	void unplug_drive(unsigned int port,bool unplug);
	void set_irq(bool level);
	void state_devices(USBState &s);

	const unsigned int index;
	const unsigned int irq;
	const unsigned int ports;
	bool bus_master = true;
	bool intx_enabled = true;
	bool irq_raised = false;
	int tablet_port = -1;				/* from 0, -1 = none */
	bool tablet_exclusive = true;
	USBDevice *device[USB_MAX_PORTS] = {};
	bool unplugged[USB_MAX_PORTS] = {};		/* by the user, the drive is still there */

protected:
	void schedule(unsigned int kind,double ms);
	void unschedule(unsigned int kind);
	virtual bool port_enabled(unsigned int port) const = 0;
	uint8_t kind_on(unsigned int port) const;	/* the kind of device that belongs on this port */
	void plug(unsigned int port,uint8_t kind);
	USBDevice *find(uint8_t address) const;		/* the device that listens to this address */
	static void read_guest(uint32_t from,uint8_t *data,uint32_t n);	/* physical memory */
	static void write_guest(uint32_t to,const uint8_t *data,uint32_t n);

	static const unsigned int FRAME = 0;		/* kinds of events */
	static const unsigned int PORT_RESET = 16;	/* + port */
	static const unsigned int PORT_RESUME = 32;	/* + port */
	static const unsigned int KINDS = 48;
};

USBDevice *USB_CreateTablet(unsigned int place,USBSpeed speed);
USBController *USB_CreateOHCI(unsigned int index,unsigned int irq,unsigned int ports);
USBController *USB_CreateUHCI(unsigned int index,unsigned int irq,unsigned int ports);
USBController *USB_CreateEHCI(unsigned int index,unsigned int irq,unsigned int ports);
USBController *USB_CreateXHCI(unsigned int index,unsigned int irq,unsigned int ports);

#endif
