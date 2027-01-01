/*
 *  Copyright (C) 2002-2021  The DOSBox Team
 *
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

#include <assert.h>
#include <string.h>
#include "dosbox.h"
#include "inout.h"
#include "logging.h"
#include "paging.h"
#include "mem.h"
#include "pci_bus.h"
#include "setup.h"
#include "debug.h"
#include "callback.h"
#include "regs.h"
#include "../ints/int10.h"
#include "voodoo.h"
#include "control.h"

bool pcibus_enable = false;
bool log_pci = false;

bool has_pcibus_enable(void) {
    return pcibus_enable;
}

static uint32_t pci_caddress=0;			// current PCI addressing

static PCI_Device* pci_devices[PCI_MAX_PCIBUSSES][PCI_MAX_PCIDEVICES]={{NULL}};		// registered PCI devices
static PCI_Device* ISA_PCI=NULL;		// PCI to ISA bridge

// PCI address
// 31    - set for a PCI access
// 30-24 - 0
// 23-16 - bus number			(0x00ff0000)
// 15-11 - device number (slot)	(0x0000f800)
// 10- 8 - subfunction number	(0x00000700)
//  7- 2 - config register #	(0x000000fc)

static void write_pci_addr(Bitu port,Bitu val,Bitu iolen) {
    (void)iolen;//UNUSED
    (void)port;//UNUSED
    if (log_pci) LOG(LOG_PCI,LOG_DEBUG)("Write PCI address :=%x",(int)val);
	pci_caddress=(uint32_t)val;
}

static void write_pci(Bitu port,Bitu val,Bitu iolen) {
	if (log_pci) LOG(LOG_PCI,LOG_DEBUG)("Write PCI data port %x :=%x (len %d)",(int)port,(int)val,(int)iolen);

	if (pci_caddress & 0x80000000) {
		uint8_t busnum = (uint8_t)((pci_caddress >> 16) & 0xff);
		uint8_t devnum = (uint8_t)((pci_caddress >> 11) & 0x1f);
		uint8_t fctnum = (uint8_t)((pci_caddress >> 8) & 0x7);
		uint8_t regnum = (uint8_t)((pci_caddress & 0xfc) + (port & 0x03));
		if (log_pci) LOG(LOG_PCI,LOG_DEBUG)("  Write to device %x register %x (function %x) (:=%x)",(int)devnum,(int)regnum,(int)fctnum,(int)val);

		if (busnum >= PCI_MAX_PCIBUSSES) return;
		if (devnum >= PCI_MAX_PCIDEVICES) return;

		PCI_Device* dev=pci_devices[busnum][devnum];
		if (dev == NULL) return;
		dev->config_write(regnum,iolen,(uint32_t)val);
		dev->config_written(regnum,iolen);
	}
}


static Bitu read_pci_addr(Bitu port,Bitu iolen) {
    (void)port;//UNUSED
    (void)iolen;//UNUSED
	if (log_pci) LOG(LOG_PCI,LOG_DEBUG)("Read PCI address -> %x",pci_caddress);
	return pci_caddress;
}

static Bitu read_pci(Bitu port,Bitu iolen) {
	if (log_pci) LOG(LOG_PCI,LOG_DEBUG)("Read PCI data -> %x",pci_caddress);

	if (pci_caddress & 0x80000000UL) {
		uint8_t busnum = (uint8_t)((pci_caddress >> 16U) & 0xffU);
		uint8_t devnum = (uint8_t)((pci_caddress >> 11U) & 0x1fU);
		uint8_t fctnum = (uint8_t)((pci_caddress >> 8U) & 0x7U);
		uint8_t regnum = (uint8_t)((pci_caddress & 0xfcu) + (port & 0x03U));
		if (log_pci) LOG(LOG_PCI,LOG_DEBUG)("  Read from device %x register %x (function %x)",(int)devnum,(int)regnum,(int)fctnum);

		if (busnum >= PCI_MAX_PCIBUSSES) return ~0UL;
		if (devnum >= PCI_MAX_PCIDEVICES) return ~0UL;

		PCI_Device* dev=pci_devices[busnum][devnum];
		if (dev == NULL) return ~0UL;
		return dev->config_read(regnum,iolen);
	}

	return ~0UL;
}


/* Entry point for protected mode, which INT 1Ah AX=B101h returns in EDI. It is called with a far call from 32-bit code, with
 * the registers of INT 1Ah. There are no flags on the stack as with an interrupt, the carry flag is returned as it is. */
static Bitu PCI_PM_Handler() {
	bool ok = false;
	if (reg_ah == 0xB1) ok = PCI_BIOS_Call();
	else reg_ah = 0x81;	/* function not supported */
	SETFLAGBIT(CF,!ok);
	return CBRET_NONE;
}

PCI_Device::~PCI_Device() {
}

PCI_Device::PCI_Device(uint16_t vendor, uint16_t device) {
	memset(config,0,256);		/* zero config space */
	memset(config_writemask,0,256);	/* none of it is writeable */
	setVendorID(vendor);
	setDeviceID(device);

	/* default: allow setting/clearing some bits in the Command register */
	host_writew(config_writemask+0x04,0x0403);	/* allow changing mem/io enable and interrupt disable */
}

/* Base of the S3 cards and the DOSBox Integrated Device: the video memory is where BAR 0 puts it, if the command register
 * has the memory space on. */
void VGA_PCIWindowChanged(uint32_t base,uint32_t mask,bool moved); /* vga_memory.cpp */

class PCI_LFBDevice:public PCI_Device {
public:
	PCI_LFBDevice(uint16_t vendor,uint16_t device):PCI_Device(vendor,device) { }
	/* after a reset the window is where "svga lfb base" puts it */
	void power_on(void) {
		config[0x04] = 0x23;	// command register (vga palette snoop, ports enabled, memory space enabled)
		config[0x05] = 0x00;
		host_writed(config+0x10,(((uint32_t)S3_LFB_BASE)&0xfffffff0) | 0x8);
	}
	bool MemoryEnabled(void) const {
		return (config[0x04] & 0x02u) != 0;
	}
	uint32_t Base(void) const {
		return host_readd(config+0x10) & 0xfffffff0u;
	}
	void config_written(uint8_t regnum,Bitu iolen) override {
		const bool moved = config_touches(regnum,iolen,0x10,0x13);
		if (moved || config_touches(regnum,iolen,0x04,0x04)) changed(moved);
	}
	/* the chip registers with the position of the window are in the state of the video card, which is loaded later */
	void config_loaded() override {
		changed(false);
	}
private:
	void changed(bool moved) {
		VGA_PCIWindowChanged(Base(),host_readd(config_writemask+0x10),moved);
	}
};

class PCI_DOSBoxIGVGADevice:public PCI_LFBDevice {
private:
	static const uint16_t vendor=0xD05B;		// DOSBox
	static const uint16_t device=0x6845;		// VGA device
public:
	PCI_DOSBoxIGVGADevice():PCI_LFBDevice(vendor,device) {
		Bitu vmmask = bitop::rounduppow2mask(vga.mem.memsize - 1u); // vga.mem.memmask is not yet initialized here

		config[0x08] = 0x00;	// revision ID

		config[0x09] = 0x00;	// interface
		config[0x0a] = 0x00;	// subclass type (vga compatible)
		config[0x0b] = 0x03;	// class type (display controller)
		config[0x0c] = 0x00;	// cache line size
		config[0x0d] = 0x00;	// latency timer
		config[0x0e] = 0x00;	// header type (other)

		config[0x3c] = 0xff;	// no irq

		// reset (command register and BAR0: power_on())
		config[0x06] = 0x80;	// status register (medium timing, fast back-to-back)
		config[0x07] = 0x02;

		host_writew(config_writemask+0x04,0x0023);	/* allow changing mem/io enable and VGA palette snoop */
		host_writed(config_writemask+0x10,(uint32_t)(~vmmask));	/* BAR0: memory resource aligned to vmemsize */
		power_on();
	}
};

class PCI_VGADevice:public PCI_LFBDevice {
private:
	static const uint16_t vendor=0x5333;		// S3
//	static const uint16_t device=0x8811;		// trio64
//	static const uint16_t device=0x8810;		// trio32
public:
	static uint16_t GetDevice(void) {
		switch (s3Card) {
			case S3_86C928:
				return 0x88B0; // FIXME: Datasheet does not list PCI info at all. @TC1995 suggests the PCI version return 0xb0 for CR30, so this is probably the same here.
			case S3_Vision864:
				return 0x88C0; // Vision864, 0x88C0 or 0x88C1
			case S3_Vision868:
				return 0x8880; // Vision868, 0x8880 or 0x8881. S3 didn't list this in their datasheet, but Windows 95 INF files listed it anyway
			case S3_Vision964:
				return 0x88d0; // Vision964, 0x88d0, 0x88d1, 0x88d2 or 0x88d3
			case S3_Vision968:
				return 0x88f0; // Vision968, 0x88f0, 0x88f1, 0x88f2 or 0x88f3
			case S3_Trio32:
				return 0x8810; // Trio32. 0x8810 or 0x8811
			case S3_Trio64:
			case S3_Trio64V:
				return 0x8811; // Trio64 (rev 00h) / Trio64V+ (rev 40h)
			case S3_ViRGE:
				return 0x5631;
			case S3_ViRGEDX:
			case S3_ViRGEGX:
				return 0x8A01; // ViRGE/DX and ViRGE/GX share it, CR6F bit 0 tells them apart
			case S3_ViRGEVX:
				return 0x883D;
			default:
				break;
		};

		return 0x8811; // Trio64 DOSBox SVN default even though SVN is closer to Vision864 functionally
	}
	PCI_VGADevice():PCI_LFBDevice(vendor,GetDevice()) {
		// init (S3 graphics card)

		// revision ID
		if (s3Card == S3_Trio64V)
			config[0x08] = 0x40; // Trio64V+ datasheet, page 280, PCI "class code". "Hardwired to 0300004xh" (revision is 40h or more)
		else
			config[0x08] = 0x00; // Trio32/Trio64 datasheet, page 242, PCI "class code". "Hardwired to 03000000h"

		config[0x09] = 0x00;	// interface
		config[0x0a] = 0x00;	// subclass type (vga compatible)
		config[0x0b] = 0x03;	// class type (display controller)
		config[0x0c] = 0x00;	// cache line size
		config[0x0d] = 0x00;	// latency timer
		config[0x0e] = 0x00;	// header type (other)

		config[0x3c] = 0xff;	// no irq

		// reset (command register and BAR0: power_on())
		config[0x06] = 0x80;	// status register (medium timing, fast back-to-back)
		config[0x07] = 0x02;

		host_writew(config_writemask+0x04,0x0023);	/* allow changing mem/io enable and VGA palette snoop */

		switch (s3Card) {
			case S3_86C928:
			case S3_Vision864:
			case S3_Vision964:
			case S3_Trio32:
			case S3_Trio64:
				host_writed(config_writemask+0x10,0xFF800000);	/* BAR0: memory resource 8MB aligned [22:0 reserved] */
				break;
			case S3_Vision868:
			case S3_Vision968:
			case S3_Trio64V:
			case S3_ViRGE:
			case S3_ViRGEDX:
			case S3_ViRGEGX:
			case S3_ViRGEVX:
				host_writed(config_writemask+0x10,0xFC000000);	/* BAR0: memory resource 64MB aligned [25:0 reserved] */
				break;
			default:
				host_writed(config_writemask+0x10,0xFF800000);	/* BAR0: memory resource 8MB aligned [22:0 reserved] */
				break;
		};
		power_on();
	}
};


/* ATI Mach32 PCI (68800AX, "ATI Graphics Ultra Pro PCI (mach32)" in Windows 95's MSDISP.INF). Mach32 register guide p.22-23:
 * device ID 4158h, command bits 0 (I/O), 1 (memory) and 5 (palette snoop), class 03h subclass 00h, the memory aperture
 * base at 10h. The aperture is 4MB on PCI (MEM_CFG bits 1:0 0 or 2), so BAR 0 is 4MB aligned. vga_mach8.cpp takes the
 * aperture from here; a write to the command register or the BAR moves or hides it. */
void Mach32_PCIConfigChanged(void); /* vga_mach8.cpp */
uint32_t Mach32_PCIInitialBase(void);

class PCI_Mach32Device:public PCI_Device {
public:
	PCI_Mach32Device():PCI_Device(0x1002,0x4158) {
		config[0x08] = 0x00;	// revision
		config[0x09] = 0x00;	// interface
		config[0x0a] = 0x00;	// subclass type (vga compatible)
		config[0x0b] = 0x03;	// class type (display controller)
		config[0x0e] = 0x00;	// header type (other)
		config[0x3c] = 0xff;	// no irq
		config[0x04] = 0x03;	// command register (ports and memory space enabled)
		config[0x06] = 0x80;	// status register (fast back-to-back, medium timing)
		config[0x07] = 0x02;
		host_writew(config_writemask+0x04,0x0023);	/* allow changing mem/io enable and VGA palette snoop */
		host_writed(config_writemask+0x10,0xFFC00000);	/* BAR0: memory aperture, 4MB aligned */
		host_writed(config+0x10,Mach32_PCIInitialBase() & 0xFFC00000u);
	}
	void config_write(uint8_t regnum,Bitu iolen,uint32_t value) override {
		PCI_Device::config_write(regnum,iolen,value);
		if (regnum < 0x14 && regnum + iolen > 0x04) Mach32_PCIConfigChanged();
	}
	void config_loaded() override {
		Mach32_PCIConfigChanged();
	}
	uint32_t ApertureBase(void) {
		return host_readd(config+0x10) & 0xFFC00000u;
	}
	bool MemoryEnabled(void) {
		return (config[0x04] & 0x02u) != 0;
	}
};


class PCI_SSTDevice:public PCI_Device {
private:
	static const uint16_t vendor=0x121a;	// 3dfx
	uint16_t oscillator_ctr;
	uint16_t pci_ctr;
public:
	PCI_SSTDevice(Bitu type):PCI_Device(vendor,(type==2)?0x0002:0x0001) {
		oscillator_ctr=0;
		pci_ctr=0;

		// init (3dfx voodoo)
		config[0x08] = 0x02;	// revision
		config[0x09] = 0x00;	// interface
		config[0x0a] = 0x00;	// subclass code (video/graphics controller)
		config[0x0b] = 0x04;	// class code (multimedia device)
		config[0x0e] = 0x00;	// header type (other)

		// reset
		config[0x04] = 0x02;	// command register (memory space enabled)
		config[0x05] = 0x00;
		config[0x06] = 0x80;	// status register (fast back-to-back)
		config[0x07] = 0x00;

		config[0x3c] = 0xff;	// no irq

		host_writew(config_writemask+0x04,0x0123);	/* allow changing mem/io enable, B2B enable, and VGA palette snoop */

		host_writed(config_writemask+0x10,0xFF000000);	/* BAR0: memory resource 16MB aligned */
		/* not VOODOO_INITIAL_LFB: with more than 3.25GB of memory the window is above that */
		host_writed(config+0x10,(VOODOO_PCI_GetLFB()&0xfffffff0) | 0x8);

		if (getDeviceID() >= 2) {
			config[0x40] = 0x00;
			config[0x41] = 0x40;	// voodoo2 revision ID (rev4)
			config[0x42] = 0x01;
			config[0x43] = 0x00;
		}
	}

	void config_write(uint8_t regnum,Bitu iolen,uint32_t value) override {
		if (iolen == 1) {
			const unsigned char mask = config_writemask[regnum];
			const unsigned char nmask = ~mask;

			/* configuration write masks apply here as well */
			config[regnum] =
				((unsigned char)value & mask) +
				(config[regnum] & nmask);

			switch (regnum) { /* FIXME: I hope I ported this right --J.C. */
				case 0x10:
				case 0x11:
				case 0x12:
				case 0x13:
					VOODOO_PCI_SetLFB(host_readd(config+0x10)&0xfffffff0UL); /* need to act on the new (masked off) value */
					break;
				case 0x40:
					VOODOO_PCI_InitEnable(value&7);
					break;
				case 0xc0:
					VOODOO_PCI_Enable(true);
					break;
				case 0xe0:
					VOODOO_PCI_Enable(false);
					break;
				default:
					break;
			}
		}
		else {
			PCI_Device::config_write(regnum,iolen,value); /* which will break down I/O into 8-bit */
		}
	}
	/* the window; the state of the chip itself is not in save states */
	void config_loaded() override {
		VOODOO_PCI_SetLFB(host_readd(config+0x10)&0xfffffff0UL);
	}
	uint32_t config_read(uint8_t regnum,Bitu iolen) override {
		if (iolen == 1) {
			switch (regnum) {
				case 0x4c: /* FIXME: I hope I ported this right --J.C. */
				case 0x4d:
				case 0x4e:
				case 0x4f:
					LOG(LOG_PCI,LOG_DEBUG)("SST ParseReadRegister STATUS %x",regnum);
					break;

				case 0x54: /* FIXME: I hope I ported this right --J.C. */
					if (getDeviceID() >= 2) {
						oscillator_ctr++;
						pci_ctr--;
						return (oscillator_ctr | (((unsigned long)pci_ctr<<16ul) & 0x0fff0000ul)) & 0xffu;
					}
					break;
				case 0x55:
					if (getDeviceID() >= 2)
						return ((oscillator_ctr | (((unsigned long)pci_ctr<<16ul) & 0x0fff0000ul)) >> 8ul) & 0xffu;
					break;
				case 0x56:
					if (getDeviceID() >= 2)
						return ((oscillator_ctr | (((unsigned long)pci_ctr<<16ul) & 0x0fff0000ul)) >> 16ul) & 0xffu;
					break;
				case 0x57:
					if (getDeviceID() >= 2)
						return ((oscillator_ctr | (((unsigned long)pci_ctr<<16ul) & 0x0fff0000ul)) >> 24ul) & 0xffu;
					break;
				default:
					break;
			}

			return config[regnum];
		}
		else {
			return PCI_Device::config_read(regnum,iolen); /* which will break down I/O into 8-bit */
		}
	}
};

static bool initialized = false;

static IO_WriteHandleObject PCI_WriteHandler[5];
static IO_ReadHandleObject PCI_ReadHandler[5];

static CALLBACK_HandlerObject callback_pci;
static bool pcibios_pm_entry = true;

static PhysPt GetPModeCallbackPointer(void) {
	return Real2Phys(callback_pci.Get_RealPointer());
}

static bool IsInitialized(void) {
	return initialized;
}

// set up port handlers and configuration data
static void InitializePCI(void) {
	// log
	LOG(LOG_MISC,LOG_DEBUG)("InitializePCI(): reinitializing PCI bus emulation");

	// install PCI-addressing ports
	PCI_WriteHandler[0].Install(0xcf8,write_pci_addr,IO_MD);
	PCI_ReadHandler[0].Install(0xcf8,read_pci_addr,IO_MD);
	// install PCI-register read/write handlers
	for (Bitu ct=0;ct<4;ct++) {
		Bitu msk = IO_MB | ((ct & 1) ? 0 : IO_MW) | ((ct & 3) ? 0 : IO_MD);;
		PCI_WriteHandler[1+ct].Install(0xcfc+ct,write_pci,msk);
		PCI_ReadHandler[1+ct].Install(0xcfc+ct,read_pci,msk);
	}

	callback_pci.Install(&PCI_PM_Handler,CB_RETF,"PCI PM"); /* RETF is a 32-bit one in 32-bit code */

	initialized=true;
}

/* Interrupt pin (0=none 1=INTA#) and line of a device, for the ACPI tables. False if there is no such device. */
bool PCI_GetInterrupt(unsigned int bus,unsigned int slot,uint8_t &pin,uint8_t &line) {
	if (bus >= PCI_MAX_PCIBUSSES || slot >= PCI_MAX_PCIDEVICES) return false;
	const PCI_Device *dev = pci_devices[bus][slot];
	if (dev == NULL) return false;
	pin = dev->config[0x3d];
	line = dev->config[0x3c];
	return true;
}

/* Class and subclass of a device (0300h = VGA), for the SMBIOS tables. -1 if there is no such device. */
int PCI_GetDeviceClass(unsigned int bus,unsigned int slot) {
	if (bus >= PCI_MAX_PCIBUSSES || slot >= PCI_MAX_PCIDEVICES || pci_devices[bus][slot] == NULL) return -1;
	return host_readw(pci_devices[bus][slot]->config + 0x0a);
}

/* does a PCI device have I/O ports in this range (base address registers)? */
bool PCI_UsesIO(const uint32_t first,const uint32_t last) {
	for (unsigned int bus=0;bus < PCI_MAX_PCIBUSSES;bus++) {
		for (unsigned int slot=0;slot < PCI_MAX_PCIDEVICES;slot++) {
			const PCI_Device *dev = pci_devices[bus][slot];
			if (dev == NULL) continue;
			for (unsigned int reg=0x10;reg < 0x28;reg += 4) {
				const uint32_t bar = host_readd(dev->config+reg), mask = host_readd(dev->config_writemask+reg) & 0xFFFCu;
				if (!(bar & 1u) || mask == 0 || (bar & 0xFFFCu) == 0) continue;
				const uint32_t base = bar & 0xFFFCu, size = mask & (~mask + 1u);
				if (base <= last && first < base + size) return true;
			}
		}
	}
	return false;
}

bool UnregisterPCIDevice(PCI_Device* device) {
	unsigned int bus,dev;

	for (bus=0;bus < PCI_MAX_PCIBUSSES;bus++) {
		for (dev=0;dev < PCI_MAX_PCIDEVICES;dev++) {
			if (pci_devices[bus][dev] == device) {
				pci_devices[bus][dev] = NULL;
				return true;
			}
		}
	}

	return false;
}

// register PCI device to bus and setup data
Bits RegisterPCIDevice(PCI_Device* device, Bits bus=-1, Bits slot=-1) {
	if (device == NULL) return -1;
	if (bus >= PCI_MAX_PCIBUSSES) return -1;
	if (slot >= PCI_MAX_PCIDEVICES) return -1;

	if (!initialized) InitializePCI();

	if (bus < 0 || slot < 0) {
		Bits try_bus,try_slot;

		try_bus = (bus < 0) ? 0 : bus;
		try_slot = (slot < 0) ? 0 : slot; /* NTS: Most PCI implementations have a motherboard chipset or PCI bus device at slot 0 */
		while (pci_devices[try_bus][try_slot] != NULL) {
			if (slot >= 0 || (try_slot+1) >= PCI_MAX_PCIDEVICES) {
				if (slot < 0) try_slot = 0;
				try_bus++;

				if (bus >= 0 || try_bus >= PCI_MAX_PCIBUSSES)
					break;
			}
			else if (slot < 0) {
				try_slot++;
			}
		}

		bus = try_bus;
		slot = try_slot;
	}

	if (bus >= PCI_MAX_PCIBUSSES || slot >= PCI_MAX_PCIDEVICES)
		return -1;

	if (pci_devices[bus][slot] != NULL) E_Exit("PCI interface error: attempted to fill slot already taken");
	pci_devices[bus][slot]=device;
	return slot;
}

static void Deinitialize(void) {
	initialized=false;
	pci_caddress=0;

	// install PCI-addressing ports
	PCI_WriteHandler[0].Uninstall();
	PCI_ReadHandler[0].Uninstall();
	// install PCI-register read/write handlers
	for (Bitu ct=0;ct<4;ct++) {
		PCI_WriteHandler[1+ct].Uninstall();
		PCI_ReadHandler[1+ct].Uninstall();
	}

	// remove callback
	callback_pci.Uninstall();

	// disconnect all PCI devices
	for (Bitu bus=0;bus<PCI_MAX_PCIBUSSES;bus++) {
		for (Bitu i=0;i < PCI_MAX_PCIDEVICES;i++) {
			if (pci_devices[bus][i] != NULL) {
				if (pci_devices[bus][i] == ISA_PCI) ISA_PCI = NULL;
				delete pci_devices[bus][i];
				pci_devices[bus][i] = NULL;
			}
		}
	}
}

/* PCI to ISA bridge of the PIIX3/PIIX4, configuration space only. The ISA bus works without it, but an OS that
 * finds its devices on the PCI bus looks for the ISA bus behind such a bridge. Windows XP without ACPI does not
 * use the PnP BIOS devices (IDE, keyboard) without one. */
class PCI_PIIX_ISA_Device:public PCI_Device {
public:
	static constexpr int slot = 6; /* the IDE function of the PIIX is device 7, see ide.cpp */

	PCI_PIIX_ISA_Device(bool piix4):PCI_Device(0x8086,piix4 ? 0x7110 : 0x7000) {
		config[0x08] = piix4 ? 0x02 : 0x01;	// revision
		config[0x09] = 0x00;	// interface
		config[0x0a] = 0x01;	// subclass (ISA bridge)
		config[0x0b] = 0x06;	// class (bridge)
		config[0x0e] = 0x00;	// header type (one function)

		/* memory, I/O and bus master are always on */
		host_writew(config+0x04,0x0007);
		host_writew(config_writemask+0x04,0x0000);
		host_writew(config+0x06,0x0280);	// medium DEVSEL, fast back-to-back

		/* registers a BIOS or OS may program, at their power-on values. They have no effect. */
		config[0x4c] = 0x4d;	// ISA I/O recovery timer
		config[0x4e] = 0x03;	// X-bus chip select
		config[0x69] = 0x02;	// top of memory
		config_writemask[0x4c] = config_writemask[0x4e] = config_writemask[0x4f] = config_writemask[0x69] = 0xff;
		for (unsigned int i=0x60;i < 0x64;i++) {	// PIRQ route control: not routed
			config[i] = 0x80;
			config_writemask[i] = 0x8f;
		}
	}
};

int PCI_GetISABridgeSlot(void) {
	return (ISA_PCI != NULL) ? PCI_PIIX_ISA_Device::slot : -1;
}

static PCI_LFBDevice *S3_PCI=NULL;
static PCI_Device *SST_PCI=NULL;
static PCI_LFBDevice *DOSBoxIG_PCI=NULL;

extern bool enable_pci_vga;

void PCI_AddSVGADOSBoxIG_Device(void) {
	if (!pcibus_enable || !enable_pci_vga) return;

	if (DOSBoxIG_PCI == NULL) {
		if ((DOSBoxIG_PCI=new PCI_DOSBoxIGVGADevice()) == NULL)
			return;

		RegisterPCIDevice(DOSBoxIG_PCI);
	}
}

void PCI_RemoveSVGADOSBoxIG_Device(void) {
	if (DOSBoxIG_PCI != NULL) {
		UnregisterPCIDevice(DOSBoxIG_PCI);
		DOSBoxIG_PCI = NULL;
	}
}

void PCI_AddSVGAS3_Device(void) {
	if (!pcibus_enable || !enable_pci_vga) return;

	if (S3_PCI == NULL) {
		if ((S3_PCI=new PCI_VGADevice()) == NULL)
			return;

		RegisterPCIDevice(S3_PCI);
	}
}

/* Is the S3 card or the DOSBox Integrated Device a PCI device? Then: BAR 0, and whether the memory space is on. */
bool PCI_GetLFB(uint32_t &base,bool &enabled) {
	const PCI_LFBDevice *dev = (svgaCard == SVGA_DOSBoxIG) ? DOSBoxIG_PCI : S3_PCI;
	if (dev == NULL) return false;
	base = dev->Base();
	enabled = dev->MemoryEnabled();
	return true;
}

/* reset of the machine, after S3_LFB_BASE has been set again */
void PCI_ResetLFB(void) {
	if (S3_PCI != NULL) S3_PCI->power_on();
	if (DOSBoxIG_PCI != NULL) DOSBoxIG_PCI->power_on();
}

static PCI_Mach32Device *Mach32_PCI=NULL;

/* ATI Mach32 as a PCI card: true if it is one */
bool PCI_AddSVGAMach32_Device(void) {
	if (!pcibus_enable || !enable_pci_vga) return false;

	if (Mach32_PCI == NULL) {
		if ((Mach32_PCI=new PCI_Mach32Device()) == NULL)
			return false;

		RegisterPCIDevice(Mach32_PCI);
	}
	return true;
}

/* the aperture base in BAR 0, and whether the memory space is on */
uint32_t PCI_Mach32ApertureBase(void) {
	return (Mach32_PCI != NULL) ? Mach32_PCI->ApertureBase() : 0u;
}

bool PCI_Mach32MemoryEnabled(void) {
	return Mach32_PCI != NULL && Mach32_PCI->MemoryEnabled();
}

void PCI_RemoveSVGAS3_Device(void) {
	if (S3_PCI != NULL) {
		UnregisterPCIDevice(S3_PCI);
		S3_PCI = NULL;
	}
}

void PCI_AddSST_Device(Bitu type) {
	if (!pcibus_enable) return;

	if (SST_PCI == NULL) {
		Bitu ctype = 1;

		switch (type) {
			case 1:
			case 2:
				ctype = type;
				break;
			default:
				LOG(LOG_PCI,LOG_WARN)("PCI:SST: Invalid board type %x specified",(int)type);
				break;
		}

		LOG(LOG_MISC,LOG_DEBUG)("Initializing Voodoo/3DFX PCI device");
		if ((SST_PCI=new PCI_SSTDevice(ctype)) == NULL)
			return;

		RegisterPCIDevice(SST_PCI);
	}
}

void PCI_RemoveSST_Device(void) {
	if (SST_PCI != NULL) {
		UnregisterPCIDevice(SST_PCI);
		delete SST_PCI;
		SST_PCI = NULL;
	}
}

/* physical address of the entry point for protected mode, 0 if there is none */
PhysPt PCI_GetPModeInterface(void) {
	if (!pcibus_enable || !pcibios_pm_entry) return 0;
	return GetPModeCallbackPointer();
}

bool PCI_IsInitialized() {
	return IsInitialized();
}

void PCI_OnPowerOn(Section *sec) {
    (void)sec;//UNUSED
	Section_prop * secprop=static_cast<Section_prop *>(control->GetSection("dosbox"));
	assert(secprop != NULL);

	Deinitialize();

	pcibus_enable = secprop->Get_bool("enable pci bus");
	pcibios_pm_entry = secprop->Get_bool("pci bios protected mode entry point");
	if (pcibus_enable) InitializePCI();

	const std::string bridge = secprop->Get_string("pci isa bridge");
	if (pcibus_enable && !IS_PC98_ARCH && (bridge == "piix3" || bridge == "piix4")) {
		ISA_PCI = new PCI_PIIX_ISA_Device(bridge == "piix4");
		RegisterPCIDevice(ISA_PCI,0,PCI_PIIX_ISA_Device::slot);
		LOG(LOG_MISC,LOG_DEBUG)("PCI to ISA bridge (%s) is PCI device %d",bridge.c_str(),PCI_PIIX_ISA_Device::slot);
	}
}

void PCI_ShutDown(Section* sec) {
    (void)sec;//UNUSED
	Deinitialize();
}

void PCIBUS_Init() {
	Section_prop * secprop=static_cast<Section_prop *>(control->GetSection("dosbox"));
	assert(secprop != NULL);

	LOG(LOG_MISC,LOG_DEBUG)("Initializing PCI bus emulation");

	initialized=false;
	for (Bitu bus=0;bus<PCI_MAX_PCIBUSSES;bus++)
		for (Bitu devct=0;devct<PCI_MAX_PCIDEVICES;devct++)
			pci_devices[bus][devct]=NULL;

	AddExitFunction(AddExitFunctionFuncPair(PCI_ShutDown),false);
	AddVMEventFunction(VM_EVENT_POWERON,AddVMEventFunctionFuncPair(PCI_OnPowerOn));

    /* NTS: PCI emulation does not have to change anything when entering into PC-98 mode.
     *      I/O ports for PCI bus control are the SAME on both platforms (0xCF8-0xCFF). */
}

/* save states: the address register and what the guest wrote to the configuration space of the devices that do not
 * save it themselves. Only the writable bits are loaded, and only into the same device in the same slot. The name puts
 * it after "Memory" and before "Vga" in the loading order. */
namespace {
class SerializePCI : public SerializeGlobalPOD {
public:
	SerializePCI() : SerializeGlobalPOD("PCI") {}

	bool optional() const override { return true; }

private:
	static const uint8_t version = 1;

	void getBytes(std::ostream& stream) override {
		SerializeGlobalPOD::getBytes(stream);

		const uint8_t v = version;
		uint16_t count = 0;
		for (unsigned int bus=0;bus < PCI_MAX_PCIBUSSES;bus++)
			for (unsigned int slot=0;slot < PCI_MAX_PCIDEVICES;slot++)
				if (pci_devices[bus][slot] != NULL && !pci_devices[bus][slot]->config_saved_elsewhere()) count++;

		WRITE_POD(&v,v);
		WRITE_POD(&pci_caddress,pci_caddress);
		WRITE_POD(&count,count);
		for (unsigned int bus=0;bus < PCI_MAX_PCIBUSSES;bus++) {
			for (unsigned int slot=0;slot < PCI_MAX_PCIDEVICES;slot++) {
				const PCI_Device *dev = pci_devices[bus][slot];
				if (dev == NULL || dev->config_saved_elsewhere()) continue;
				const uint8_t where[2] = { (uint8_t)bus,(uint8_t)slot };
				WRITE_POD(&where,where);
				WRITE_POD(&dev->config,dev->config);
			}
		}
	}

	void setBytes(std::istream& stream) override {
		SerializeGlobalPOD::setBytes(stream);

		uint8_t v = 0;
		uint16_t count = 0;
		READ_POD(&v,v);
		if (v != version) {
			LOG_MSG("PCI: save state version %u not supported, configuration space not loaded",(unsigned int)v);
			return;
		}
		uint32_t address = 0;
		READ_POD(&address,address);
		if (initialized) pci_caddress = address;

		READ_POD(&count,count);
		for (unsigned int n=0;n < count && stream.good();n++) {
			uint8_t where[2] = { 0,0 };
			unsigned char config[256] = {};
			READ_POD(&where,where);
			READ_POD(&config,config);
			if (!stream.good()) break;

			PCI_Device *dev = (where[0] < PCI_MAX_PCIBUSSES && where[1] < PCI_MAX_PCIDEVICES) ? pci_devices[where[0]][where[1]] : NULL;
			if (dev == NULL || dev->config_saved_elsewhere() || memcmp(dev->config,config,4) != 0) {
				LOG_MSG("PCI: the save state has a device %04x:%04x at %u:%u that this machine does not have there, its configuration is not loaded",
					(unsigned int)host_readw(config),(unsigned int)host_readw(config+2),(unsigned int)where[0],(unsigned int)where[1]);
				continue;
			}
			for (unsigned int i=0;i < 256;i++) {
				const unsigned char mask = dev->config_writemask[i];
				dev->config[i] = (unsigned char)((dev->config[i] & ~mask) | (config[i] & mask));
			}
			dev->config_loaded();
		}
	}
} dummy_pci;
}
