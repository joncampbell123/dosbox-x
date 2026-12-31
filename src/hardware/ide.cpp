/*
 *  IDE ATA/ATAPI and controller emulation for DOSBox-X
 *  Copyright (C) 2012-2022 Jonathan Campbell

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

/* $Id: ide.cpp,v 1.49 2009-04-10 09:53:04 c2woody Exp $ */

#include <math.h>
#include <assert.h>
#include <string.h>
#include <map>
#include <vector>
#include <string>
#include <algorithm>
#include <sstream>
#include "dosbox.h"
#include "inout.h"
#include "pic.h"
#include "mem.h"
#include "paging.h"
#include "cpu.h"
#include "ide.h"
#include "scsi.h"
#include "ahci.h"
#include "usb.h"
#include "menu.h"
#include "mixer.h"
#include "timer.h"
#include "setup.h"
#include "control.h"
#include "callback.h"
#include "bios_disk.h"
#include "../src/dos/cdrom.h"
#include "bios.h"
#include "pci_bus.h"

#if defined(_MSC_VER)
# pragma warning(disable:4244) /* const fmath::local::uint64_t to double possible loss of data */
# pragma warning(disable:4305) /* truncation from double to float */
#endif

#ifdef _MSC_VER
# define MIN(a,b) ((a) < (b) ? (a) : (b))
#else
# define MIN(a,b) std::min(a,b)
#endif

#if defined(_MSC_VER)
# pragma warning(disable:4065) /* switch statement no case labels */
#endif

static inline unsigned int ide_chs_cylinder(const uint16_t lba[3]) {
    return ((unsigned int)lba[1] & 0xffu) | (((unsigned int)lba[2] & 0xffu) << 8u);
}

struct IDEEventPack {
#if defined(HX_DOS) || (defined(__MINGW32__) && !defined(__MINGW64_VERSION_MAJOR))
	IDEEventPack() = default;
#endif
	IDEEventPack(const unsigned int interface,const unsigned int device) : v(pack(interface,device)) {
	}
	IDEEventPack(const unsigned int nv) : v(nv) {
	}

	static inline constexpr unsigned int pack(const unsigned int interface,const unsigned int device) {
		return (interface << 1u) | device;
	}

	inline constexpr unsigned int get(void) const {
		return v;
	}

	inline constexpr unsigned int interface(void) const {
		return (v >> 1u);
	}

	inline constexpr unsigned int device(void) const {
		return (v & 1u);
	}

	inline void set(const unsigned int pk) {
		v = pk;
	}
private:
	unsigned int		v;
};

extern int bootdrive;
extern bool bootguest, bootvm, use_quick_reboot;
static unsigned char init_ide = 0;
static bool init_ide_bm = false;
extern bool int13_enable_48bitLBA;

static const unsigned char IDE_default_IRQs[4] = {
    14, /* primary */
    15, /* secondary */
    11, /* tertiary */
    10  /* quaternary */
};

static const unsigned short IDE_default_bases[4] = {
    0x1F0,  /* primary */
    0x170,  /* secondary */
    0x1E8,  /* tertiary */
    0x168   /* quaternary */
};

static const unsigned short IDE_default_alts[4] = {
    0x3F6,  /* primary */
    0x376,  /* secondary */
    0x3EE,  /* tertiary */
    0x36E   /* quaternary */
};

bool fdc_takes_port_3F7();

static void ide_pc98ctlio_w(Bitu port,Bitu val,Bitu iolen);
static Bitu ide_pc98ctlio_r(Bitu port,Bitu iolen);
static void ide_altio_w(Bitu port,Bitu val,Bitu iolen);
static Bitu ide_altio_r(Bitu port,Bitu iolen);
static void ide_baseio_w(Bitu port,Bitu val,Bitu iolen);
static Bitu ide_baseio_r(Bitu port,Bitu iolen);
bool GetMSCDEXDrive(unsigned char drive_letter,CDROM_Interface **_cdrom);
bool IDE_CDROM_Eject(int index,bool slave);

/* the IDE controllers, then those of the SCSI bus (scsi.h), the SATA ports (ahci.h) and the USB ports (usb.h) */
#define MAX_DRIVE_CONTROLLERS   (MAX_IDE_CONTROLLERS + IDE_SCSI_CONTROLLERS + SATA_MAX_PORTS + IDE_USB_CONTROLLERS)

enum IDEDeviceType {
    IDE_TYPE_NONE,
    IDE_TYPE_HDD=1,
    IDE_TYPE_CDROM
};

enum IDEDeviceState {
    IDE_DEV_READY=0,
    IDE_DEV_SELECT_WAIT,
    IDE_DEV_CONFUSED,
    IDE_DEV_BUSY,
    IDE_DEV_DATA_READ,
    IDE_DEV_DATA_WRITE,
    IDE_DEV_ATAPI_PACKET_COMMAND,
    IDE_DEV_ATAPI_BUSY
};

enum {
    IDE_STATUS_BUSY=0x80,
    IDE_STATUS_DRIVE_READY=0x40,
    IDE_STATUS_DRIVE_SEEK_COMPLETE=0x10,
    IDE_STATUS_DRQ=0x08,
    IDE_STATUS_ERROR=0x01
};

/* ATA8-ACS table B.4: is the command defined (or obsolete, which devices keep for compatibility) in the
 * standard the device follows? Reserved, vendor specific and retired command codes are aborted. */
static bool ata_opcode_defined(uint8_t op,int L) {
    int from = 0,retired = 99;
    switch (op) {
        case 0x00: case 0x10: case 0x20: case 0x21: case 0x22: case 0x23: case 0x30: case 0x31: case 0x32:
        case 0x33: case 0x3C: case 0x40: case 0x41: case 0x50: case 0x70: case 0x90: case 0x91: case 0xC4:
        case 0xC5: case 0xC6: case 0xC8: case 0xC9: case 0xCA: case 0xCB: case 0xDE: case 0xDF: case 0xE0:
        case 0xE1: case 0xE2: case 0xE3: case 0xE4: case 0xE5: case 0xE6: case 0xE8: case 0xEC: case 0xEF:
            from = 1; break;
        case 0x11: case 0x12: case 0x13: case 0x14: case 0x15: case 0x16: case 0x17: case 0x18: case 0x19:
        case 0x1A: case 0x1B: case 0x1C: case 0x1D: case 0x1E: case 0x1F:
        case 0x71: case 0x72: case 0x73: case 0x74: case 0x75: case 0x76: case 0x77: case 0x78: case 0x79:
        case 0x7A: case 0x7B: case 0x7C: case 0x7D: case 0x7E: case 0x7F:
        case 0x94: case 0x95: case 0x96: case 0x97: case 0x98: case 0x99: case 0xDB: case 0xDC: case 0xDD:
        case 0xE9:
            from = 1; retired = 4; break;
        case 0x92: case 0xED:
            from = 2; break;
        case 0x08: case 0xA0: case 0xA1: case 0xA2: case 0xB0: case 0xEE: case 0xF1: case 0xF2: case 0xF3:
        case 0xF4: case 0xF5: case 0xF6:
            from = 3; break;
        case 0x03: case 0x38: case 0x87: case 0xC0: case 0xC7: case 0xCC: case 0xCD: case 0xDA: case 0xE7:
        case 0xF8: case 0xF9:
            from = 4; break;
        case 0x24: case 0x25: case 0x26: case 0x27: case 0x29: case 0x2F: case 0x34: case 0x35: case 0x36:
        case 0x37: case 0x39: case 0x3F: case 0x42: case 0xB1: case 0xD1: case 0xEA:
            from = 6; break;
        case 0x2A: case 0x2B: case 0x3A: case 0x3B: case 0x3D: case 0x3E: case 0x51: case 0xCE:
            from = 7; break;
        case 0x45: case 0x47: case 0x57: case 0x5C: case 0x5D: case 0x5E: case 0x5F: case 0xB6:
            from = 8; break;
        default:
            return false;
    }
    return L >= from && L < retired;
}

/* ATA8-ACS table B.5: SET FEATURES subcommands by standard (Write-Read-Verify is new in ATA8-ACS) */
static bool ata_setfeature_defined(uint8_t f,int L) {
    int from = 0,retired = 99;
    switch (f) {
        case 0x03: case 0x44: case 0x55: case 0x66: case 0xAA: case 0xBB: case 0xCC:
            from = 1; break;
        case 0x01: case 0x81:
            from = 1; retired = 4; break;
        case 0x02: case 0x04: case 0x33: case 0x54: case 0x77: case 0x82: case 0x84: case 0x88: case 0x99:
        case 0x9A: case 0xAB:
            from = 3; break;
        case 0x05: case 0x31: case 0x5D: case 0x5E: case 0x85: case 0x95: case 0xDD: case 0xDE:
            from = 4; break;
        case 0x06: case 0x07: case 0x0A: case 0x86: case 0x8A:
            from = 5; break;
        case 0x42: case 0x43: case 0xC2:
            from = 7; break;
        case 0x0B: case 0x8B:
            from = 8; break;
        default:
            return false;
    }
    return L >= from && L < retired;
}

/* DMA transfer modes of each standard: multiword DMA mode 0 in ATA-1, modes 1 and 2 from ATA-2,
 * Ultra DMA 0-2 from ATA/ATAPI-4, 3-4 from ATA/ATAPI-5, 5 from ATA/ATAPI-6 */
static uint16_t ata_level_mdma(int L) { return L >= 2 ? 0x0007 : 0x0001; }
static uint16_t ata_level_udma(int L) { return L >= 6 ? 0x003F : (L >= 5 ? 0x001F : (L >= 4 ? 0x0007 : 0x0000)); }

/* IDENTIFY word 80/81: the standards and the published revision of the one followed */
static uint16_t ata_level_major(int L) { return (uint16_t)((1u << (L + 1)) - 2u); }
static uint16_t ata_level_minor(int L) {
    static const uint16_t m[9] = { 0, 0x0002, 0x0004, 0x000A, 0x0012, 0x0016, 0x0022, 0x001D, 0x0042 };
    return m[L < 1 ? 1 : (L > 8 ? 8 : L)];
}

/* ATA sector read/write/verify command properties (IDEATADevice::sector_cmd_flags) */
enum {
    ATAC_READ    = 0x0001,
    ATAC_WRITE   = 0x0002,
    ATAC_VERIFY  = 0x0004,
    ATAC_EXT     = 0x0008,          /* 48-bit address and count */
    ATAC_MULT    = 0x0010,          /* READ/WRITE MULTIPLE: blocks of the multiple sector count */
    ATAC_DMA     = 0x0020,
    ATAC_QUEUED  = 0x0040,          /* TCQ: the count is in the Feature register, the tag in the count */
    ATAC_FUA     = 0x0080,          /* forced unit access: written to the media before completion */
    ATAC_STREAM  = 0x0100,
    ATAC_LONG    = 0x0200,          /* READ/WRITE LONG: one sector plus the ECC bytes */
    ATAC_WVERIFY = 0x0400           /* WRITE VERIFY: each sector is read back after writing */
};

class IDEController;

#if 0//unused
static inline bool drivehead_is_lba48(uint8_t val) {
    return (val&0xE0) == 0x40;
}
#endif

static inline bool drivehead_is_lba(uint8_t val) {
    return (val&0xE0) == 0xE0;
}

#if 0//unused
static inline bool drivehead_is_chs(uint8_t val) {
    return (val&0xE0) == 0xA0;
}
#endif

class IDEDevice {
public:
    IDEController *controller;
    uint16_t feature,count,lba[3];  /* feature = BASE+1  count = BASE+2   lba[3] = BASE+3,+4,+5 */
    uint8_t hob_feature,hob_count,hob_lba[3]; /* the previous contents of those registers (LBA48 "high order bytes") */
    uint8_t command,drivehead,status; /* command/status = BASE+7  drivehead = BASE+6 */
    enum IDEDeviceType type;
    bool faked_command; /* if set, DOSBox is sending commands to itself */
    bool allow_writing;
    bool irq_signal;
    bool dma_cmd = false;       /* the command in progress transfers its data by DMA (bus master) */
    bool state_loaded = false;  /* the save state being loaded has this device (IDE_RestoreEvents) */
    bool motor_on;
    bool asleep;
    bool slave;
    IDEDeviceState state;
    /* feature: 0x1F1 (Word 00h in ATA specs)
         count: 0x1F2 (Word 01h in ATA specs)
        lba[3]: 0x1F3 (Word 02h) 0x1F4 (Word 03h) and 0x1F5 (Word 04h)
     drivehead: 0x1F6 (copy of last value written)
       command: 0x1F7 (Word 05h)
        status: 0x1F7 (value read back to IDE controller, including busy and drive ready bits as well as error status)

    In C/H/S modes lba[3] becomes lba[0]=sector lba[1]=cylinder-low lba[2]=cylinder-high and
    the code must read the 4-bit head number from drivehead[bits 3:0].

    "drivehead" in this struct is always maintained as a device copy of the controller's
    drivehead value. it is only updated on write, and not returned on read.

    "allow_writing" if set allows the DOS program/OS to write the registers. It is
    clear during command execution, obviously, so the state of the device is not confused
    while executing the command.

    Registers are 16-bit where applicable so future revisions of this code
    can support LBA48 commands */
public:
    /* tweakable parameters */
    double ide_select_delay;    /* time between writing 0x1F6 and drive readiness */
    double ide_spinup_delay;    /* time it takes to spin the hard disk motor up to speed */
    double ide_spindown_delay;  /* time it takes for hard disk motor to spin down */
    double ide_identify_command_delay;
public:
    void raise_irq();
    void lower_irq();
    void data_phase_ready();    /* data block ready (DRQ): PIO interrupts the host, DMA hands it to the bus master */
    int ata_level() const;      /* ATA standard the device follows (1 = ATA-1 ... 8 = ATA8-ACS) */
public:
    IDEDevice(IDEController *c,bool _slave);
    virtual ~IDEDevice();
    virtual void host_reset_begin();    /* IDE controller -> upon setting bit 2 of alt (0x3F6) */
    virtual void host_reset_complete(); /* IDE controller -> upon setting bit 2 of alt (0x3F6) */
    virtual void set_signature();       /* device signature in the registers (after reset, diagnostics) */
    virtual void execute_device_diagnostic(); /* EXECUTE DEVICE DIAGNOSTIC (90h), done by both devices */
    void abort_with_error(uint8_t err); /* end the command with ERR and this error register value, and IRQ */
    virtual void select(uint8_t ndh,bool switched_to);
    virtual void deselect();
    virtual void abort_error();
    virtual void abort_normal();
    virtual void interface_wakeup();
    virtual void writecommand(uint8_t cmd);
    virtual Bitu data_read(Bitu iolen); /* read from 1F0h data port from IDE device */
    virtual void data_write(Bitu v,Bitu iolen);/* write to 1F0h data port to IDE device */
    virtual bool command_interruption_ok(uint8_t cmd);
    virtual void abort_silent();
};

class IDEATADevice:public IDEDevice {
public:
    IDEATADevice(IDEController *c,unsigned char disk_index,bool _slave);
    ~IDEATADevice();
    void writecommand(uint8_t cmd) override;
public:
    std::string id_serial;
    std::string id_firmware_rev;
    std::string id_model;
    unsigned char bios_disk_index;
    imageDisk *getBIOSdisk();
    void update_from_biosdisk();
    virtual Bitu data_read(Bitu iolen) override; /* read from 1F0h data port from IDE device */
    virtual void data_write(Bitu v,Bitu iolen) override;/* write to 1F0h data port to IDE device */
    virtual void generate_identify_device();
    virtual void prepare_read(Bitu offset,Bitu size);
    virtual void prepare_write(Bitu offset,Bitu size);
    virtual void io_completion();
    void host_reset_complete() override;
    void set_signature() override;
    virtual void delayed_command();
public:
    /* command execution: the address and count of the command are taken from the registers when
     * the command starts, and the registers are updated from them when it ends */
    bool decode_address(bool ext,bool check);
    void update_address_registers(uint64_t addr);
    unsigned int block_count();         /* sectors in the next DRQ data block */
    bool command_is_ext();
    bool command_is_multiple();
    bool command_is_write();
    void sector_error(uint8_t err);     /* error at cur_lba: IDNF/UNC/ABRT with the registers pointing at it */
    void read_block();
    void write_block();
    void schedule(double at_ms);        /* run IDE_DelayedCommand at this time (PIC_FullIndex() based) */
    /* drive mechanics */
    void mech_init();
    double media_access(uint64_t addr,unsigned int n,bool write,double t);
    double spin_up(double t);
    double seek_ms(uint64_t to_cyl) const;
    void spin_down(double t,bool sleep);
    void note_activity(double t);
    void set_standby_timer(uint8_t v);
public:
    double bios_access(uint64_t addr,unsigned int n,IDEBiosDiskOp op,double now);
    uint64_t multiple_sector_max,multiple_sector_count;
    uint64_t heads,sects,cyls,progress_count;
    uint64_t phys_heads,phys_sects,phys_cyls; /* CHS value of IDE  */
    uint64_t LBA;
    unsigned char sector[512 * 128] = {};
    uint64_t sector_i,sector_total;
    bool geo_translate;
    /* command in progress */
    uint64_t cur_lba = 0;               /* next sector of the command */
    uint32_t cur_count = 0;             /* sectors left */
    uint32_t cur_block = 0;             /* sectors in the current DRQ data block */
    bool cmd_ext = false;               /* LBA48 command */
    bool cmd_lba = false;               /* LBA addressing (else C/H/S) */
    /* settings */
    bool write_cache = true;            /* SET FEATURES 02h/82h */
    bool read_lookahead = true;         /* SET FEATURES AAh/55h */
    /* drive mechanics: seek, rotation, read-ahead buffer, write-behind, spindle motor */
    bool instant = false;               /* [ide] hard disk instant mode */
    double rpm = 5400;
    double rev_ms = 0;                  /* one revolution */
    double sector_ms = 0;               /* one sector passing under the head */
    unsigned int media_spt = 63;        /* sectors per track on the platter */
    unsigned int media_heads = 4;
    uint64_t media_cyls = 1;
    double spin_origin = 0;             /* the disk is at angle 0 at this time */
    bool spinning = true;
    double spin_ready_at = 0;           /* up to speed at this time */
    double spinup_ms = 4000,spindown_ms = 1500;
    uint64_t head_cyl = 0;              /* cylinder the heads are on */
    bool ra_valid = false;              /* read-ahead buffer */
    uint64_t ra_first = 0,ra_next = 0,ra_limit = 0;
    double ra_time = 0;                 /* sector ra_next is read at this time */
    double mech_free_at = 0;            /* the mechanism is busy (write-behind) until this time */
    uint64_t wb_next = ~((uint64_t)0u); /* the sector after the last one the mechanism wrote */
    /* power management */
    enum { PWR_ACTIVE=0, PWR_IDLE, PWR_STANDBY, PWR_SLEEP } power = PWR_ACTIVE;
    double standby_timer_ms = 0;        /* 0 = disabled */
    double last_activity = 0;
public:
    /* ---- ATA feature sets (ATA-1 through ATA8-ACS) ---- */
    double poweron_time = 0;            /* emulated time of power-on, for timestamps and power-on hours */
    void hardware_reset();              /* hardware reset (VM reset): volatile settings revert */
    uint8_t prev_cmd = 0;               /* command before the current one, and whether it succeeded */
    uint16_t prev_feature = 0;
    bool prev_ok = false;
    uint8_t last_cmd = 0;
    uint16_t last_feature = 0;
    bool cmd_count_in_feature = false;  /* TCQ commands: the sector count is in the Feature register */
    bool revert_defaults = false;       /* SET FEATURES CCh/66h: settings revert on a software reset */
    bool heads_unloaded = false;        /* IDLE IMMEDIATE with UNLOAD FEATURE */
    bool stream_se = false;             /* a stream command continued past an error (SE) */
    void start_sector_command(unsigned int fl,double now,double overhead);
    bool stream_timeout();
    void smart_command(double now,double overhead);
    void set_features(double now,double overhead);
    bool feature_command(uint8_t cmd,double now,double overhead);
    /* generic data transfers of commands that are not sector reads or writes (logs, identify data, passwords...) */
    enum { XK_NONE=0, XK_IN_PENDING, XK_IN, XK_OUT, XK_FINISH } xk = XK_NONE;
    std::vector<uint8_t> xbuf;
    size_t xbuf_pos = 0;
    unsigned int xbuf_block = 512;      /* DRQ data block size for PIO */
    uint8_t fin_err = 0;                /* XK_FINISH: error register value, 0 = success */
    void buf_data_in(double at);        /* xbuf holds the data for the host, transfer starts at this time */
    void buf_data_out(size_t len);      /* the host sends len bytes (DRQ now), buf_out_done() when received */
    void buf_load_block();
    void buf_out_done();
    void finish_at(double at,uint8_t err = 0); /* end the command at this time (with an error, if not 0) */
    void command_ok();                  /* end the command now without error */
    /* command classification */
    unsigned int sector_cmd_flags(uint8_t cmd) const;
    /* DCO: what the device is allowed to report as supported */
    uint16_t dco_mdma = 0x0007,dco_udma = 0x003F,dco_w7 = 0x7BFF,dco_w21 = 0xF000;
    uint64_t dco_maxlba = 0;            /* highest LBA allowed (DEVICE CONFIGURATION SET), 0 = factory */
    bool dco_reduced = false,dco_frozen = false;
    uint64_t factory_LBA = 0;           /* capacity of the disk image */
    uint64_t native_LBA = 0;            /* native capacity (READ NATIVE MAX + 1), factory or reduced by DCO */
    bool has_dma() const;               /* a bus master is attached to the controller */
    bool f_smart() const { return (dco_w7 & 0x0001) != 0 && ata_level() >= 3; }
    bool f_selftest() const { return (dco_w7 & 0x0002) != 0 && ata_level() >= 5; }
    bool f_errlog() const { return (dco_w7 & 0x0004) != 0 && ata_level() >= 5; }
    bool f_security() const { return (dco_w7 & 0x0008) != 0 && ata_level() >= 3; }
    bool f_puis() const { return (dco_w7 & 0x0010) != 0 && ata_level() >= 5; }
    bool f_ncq() const;                 /* Native Command Queuing, for a SATA drive */
    bool f_tcq() const { return (dco_w7 & 0x0020) != 0 && has_dma() && !f_ncq() && ata_level() >= 4; }
    bool f_aam() const { return (dco_w7 & 0x0040) != 0 && ata_level() >= 7; }
    bool f_hpa() const { return (dco_w7 & 0x0080) != 0 && ata_level() >= 4; }
    bool f_lba48() const { return (dco_w7 & 0x0100) != 0 && int13_enable_48bitLBA && ata_level() >= 6; }
    bool f_stream() const { return (dco_w7 & 0x0200) != 0 && f_lba48() && ata_level() >= 7; }
    bool f_fua() const { return (dco_w7 & 0x0800) != 0 && f_lba48() && ata_level() >= 7; }
    bool f_selective() const { return (dco_w7 & 0x1000) != 0 && ata_level() >= 6; }
    bool f_conveyance() const { return (dco_w7 & 0x2000) != 0 && ata_level() >= 6; }
    bool f_wrv() const { return (dco_w7 & 0x4000) != 0 && ata_level() >= 8; }
    bool f_nvcache() const { return (dco_w21 & 0x8000) != 0 && f_lba48() && ata_level() >= 8; }
    bool f_nvpm() const { return (dco_w21 & 0x4000) != 0 && f_lba48() && ata_level() >= 8; }
    bool f_wunc() const { return (dco_w21 & 0x2000) != 0 && f_lba48() && ata_level() >= 8; }
    bool f_trusted() const { return (dco_w21 & 0x1000) != 0 && ata_level() >= 8; }
    /* Host Protected Area, SET MAX security extensions */
    uint64_t hpa_nv_max = 0;            /* LBA count after a hardware reset (last non-volatile SET MAX), 0 = native */
    bool hpa_nv_set = false;            /* a non-volatile SET MAX was done since the last power-on/hardware reset */
    bool hpa_by_ext = false;            /* the HPA was established by SET MAX ADDRESS EXT */
    enum { SM_INACTIVE=0, SM_UNLOCKED, SM_LOCKED, SM_FROZEN } setmax_state = SM_INACTIVE;
    uint8_t setmax_pw[32] = {};
    int setmax_unlock_count = 5;
    void set_max_address(bool ext);
    void set_max(bool data_received);
    /* Security */
    bool sec_enabled = false,sec_locked = false,sec_frozen = false,sec_maxlevel = false,sec_erase_prepared = false;
    uint8_t sec_user_pw[32] = {},sec_master_pw[32] = {};
    uint16_t sec_master_id = 0xFFFE;
    int sec_attempts = 5;
    bool security_blocks(uint8_t cmd) const; /* the command is aborted while the device is locked */
    bool sec_password_ok(const uint8_t *data,bool for_erase);
    void security_data_out();
    double erase_time_ms(bool enhanced) const;
    /* SMART */
    bool smart_enabled = true,smart_autosave = true;
    uint8_t smart_offline_status = 0x80;
    uint8_t selftest_status = 0x00;     /* self-test execution status byte */
    uint8_t selftest_sub = 0;           /* subcommand of the running self-test */
    bool selftest_running = false;
    double selftest_start = 0,selftest_end = 0;
    uint64_t selftest_fail_lba = 0;
    bool selftest_will_fail = false;
    double offline_end = 0;
    uint8_t selective_log[512] = {};
    struct SelfTestEntry { uint8_t sub,status; uint16_t hours; uint8_t checkpoint; uint64_t lba; };
    std::vector<SelfTestEntry> selftest_log;
    struct CmdRecord { uint8_t devctl; uint16_t feature,count; uint64_t lba; uint8_t device,command; uint32_t ms; };
    CmdRecord cmd_hist[5] = {};
    unsigned int cmd_hist_n = 0;
    struct ErrorEntry { CmdRecord cmds[5]; uint8_t error,status,device,state; uint16_t count; uint64_t lba; uint16_t hours; };
    std::vector<ErrorEntry> error_log;
    uint32_t error_count = 0;
    uint32_t spinup_count = 0,unload_count = 0,poweron_count = 1;
    void record_command();
    void log_error(uint8_t err);
    void selftest_start_cmd(uint8_t sub,bool captive,double now);
    void selftest_update(double now);
    void selftest_finish(uint8_t status);
    void smart_read_data(uint8_t *p);
    void smart_read_thresholds(uint8_t *p);
    uint16_t poweron_hours(double now) const;
    uint32_t poweron_ms(double now) const;
    bool smart_threshold_exceeded() const;
    /* temperature (SMART attribute C2h, SCT status and temperature history) */
    double temp_c = 25.0,temp_t = 0;
    int temp_min = 127,temp_max = -127,temp_life_min = 127,temp_life_max = -127;
    uint16_t temp_interval = 1;         /* minutes between history entries */
    int8_t temp_hist[128];
    unsigned int temp_hist_idx = 0;
    double temp_hist_t = 0;
    int current_temp(double now);
    /* logs */
    std::map<uint8_t,std::vector<uint8_t> > host_logs; /* 80h-9Fh, 16 blocks each */
    bool make_log(uint8_t addr,bool gpl,std::vector<uint8_t> &out); /* false = log not supported */
    unsigned int log_blocks(uint8_t addr,bool gpl);
    void read_log(bool gpl,uint8_t addr,unsigned int offset,unsigned int count);
    void write_log_done(bool gpl,uint8_t addr,unsigned int offset);
    /* uncorrectable sectors: WRITE UNCORRECTABLE EXT, WRITE LONG with bad ECC */
    std::map<uint64_t,uint8_t> unc_sectors; /* value: bit 0 = log errors */
    unsigned int ecc_bytes = 4;         /* READ/WRITE LONG vendor specific bytes */
    void sector_ecc(const uint8_t *data,uint8_t *ecc) const;
    /* streaming */
    struct StreamCfg { bool valid; uint8_t cctl; uint16_t au; } streams[8] = {};
    struct StreamErr { uint16_t feature; uint8_t status,error; uint64_t lba; uint16_t count; };
    std::vector<StreamErr> rd_stream_err,wr_stream_err;
    uint16_t rd_stream_err_count = 0,wr_stream_err_count = 0;
    double stream_deadline = 0;         /* 0 = no time limit */
    bool stream_rc = false;
    /* power management extensions */
    bool apm_enabled = false,aam_enabled = false,puis_enabled = false;
    uint8_t apm_level = 0xFE,aam_level = 0xFE;
    double apm_standby_ms() const;      /* idle time before APM spins the disk down, 0 = never */
    double seek_scale() const;          /* AAM: quiet seeks are slower */
    /* transfer modes */
    int pio_mode = 4,mwdma_sel = -1,udma_sel = -1;
    double dma_mb_per_s() const;
    /* TCQ (queue depth 1, the device does not release the bus) */
    bool rel_irq_en = false,serv_irq_en = false;
    /* NCQ: the queued command that failed, log page 10h */
    uint8_t ncq_error_log[512] = { 0x80 };
    uint8_t queue_tag = 0;
    /* Write-Read-Verify */
    bool wrv_enabled = false;
    uint8_t wrv_mode = 0;
    uint64_t wrv_sectors = 0,wrv_done = 0;
    bool wrv_applies(unsigned int n);
    /* buffers */
    uint8_t rw_buffer[512] = {};
    /* DOWNLOAD MICROCODE */
    std::vector<uint8_t> ucode;
    uint32_t ucode_next = 0;
    void download_microcode_done();
    /* NV Cache */
    bool nvc_pm = false;
    uint16_t nvc_min_high_s = 0;
    uint64_t nvc_size = 65536;          /* 32MB of flash */
    std::map<uint64_t,uint64_t> nvc_pinned; /* first LBA -> count */
    std::vector<std::pair<uint64_t,uint16_t> > nvc_misses;
    uint64_t nvc_pinned_count() const;
    bool nvc_covers(uint64_t lba,unsigned int n) const;
    void nvc_add(uint64_t lba,uint64_t n);
    void nvc_remove(uint64_t lba,uint64_t n);
    void nvc_data_done();
    /* SCT Command Transport */
    uint16_t sct_status = 0,sct_action = 0,sct_function = 0;
    uint16_t sct_erc_read = 0,sct_erc_write = 0;
    uint16_t sct_wc_state = 1,sct_wc_reorder = 1;
    bool sct_segment_init = false;
    enum { SCT_XFER_NONE=0, SCT_XFER_READ_LONG, SCT_XFER_WRITE_LONG, SCT_XFER_WRITE_SAME, SCT_XFER_TABLE } sct_xfer = SCT_XFER_NONE;
    uint64_t sct_lba = 0,sct_count = 0;
    uint32_t sct_pattern = 0;
    bool sct_ws_background = false,sct_ws_block = false;
    uint8_t sct_ws_data[512] = {};
    void sct_command(const uint8_t *key);
    void sct_status_page(uint8_t *p);
    void sct_write_same_stop(double now);
    bool sct_e1_read(std::vector<uint8_t> &out,unsigned int count);
    bool sct_e1_write(const uint8_t *data,unsigned int count);
    bool write_cache_on() const;
    /* sector data written or erased: the write same "segment initialized" flag and uncorrectable status go */
    void sectors_written(uint64_t lba,uint64_t n);
    /* long fills (SECURITY ERASE UNIT, WRITE SAME, SCT Write Same): written in 1ms steps by a timer event
     * at the rate of the drive, so emulation goes on while the drive works */
    enum { FILL_NONE=0, FILL_ERASE, FILL_WRITE_SAME, FILL_SCT } fill_kind = FILL_NONE;
    uint64_t fill_lba = 0,fill_left = 0,fill_done = 0;
    uint8_t fill_data[512] = {};
    double fill_rate = 1.0;             /* time per sector relative to the media rate (enhanced erase: 2) */
    bool fill_background = false;       /* the device is ready while it fills (background SCT Write Same) */
    void fill_start(int kind,uint64_t l,uint64_t n,const uint8_t *data,double rate,bool background);
    void fill_step();
    void fill_end(bool ok);
};

enum {
    LOAD_NO_DISC=0,
    LOAD_INSERT_CD,         /* user is "inserting" the CD */
    LOAD_IDLE,          /* disc is stationary, not spinning */
    LOAD_DISC_LOADING,      /* disc is "spinning up" */
    LOAD_DISC_READIED,      /* disc just "became ready" */
    LOAD_READY
};

/* A hard disk on the SCSI bus (scsi.h): the disk image, mechanics and timing of the ATA drive, with SCSI commands */
class SCSIDiskDevice:public IDEATADevice {
public:
    SCSIDiskDevice(IDEController *c,unsigned char disk_index,bool _slave) : IDEATADevice(c,disk_index,_slave) { }
    void delayed_command() override;
    void scsi_command(const uint8_t *c);
    void scsi_data_done();
    void scsi_abort();
    void scsi_reset();
    void set_sense(uint8_t key,uint8_t asc,uint8_t ascq);
public:
    uint8_t scdb[12] = {};
    SCSIPhase phase = SCSIPhase::Status;    /* what the drive waits for */
    SCSIPhase next = SCSIPhase::Status;     /* and what comes after the busy phase */
    bool check = false;                     /* CHECK CONDITION */
    uint8_t ssense[18] = {};
    std::vector<uint8_t> xfer;              /* the data phase */
    uint64_t xfer_lba = 0;                  /* the sectors that are in it */
    uint32_t xfer_left = 0;                 /* sectors to go, with those */
private:
    void then(SCSIPhase p,double at) { phase = SCSIPhase::Busy; next = p; schedule(at); }
    void good(double at) { check = false; then(SCSIPhase::Status,at); }
    void good();
    void fail(uint8_t key,uint8_t asc,uint8_t ascq);
    void data_in(size_t allocated);
    void data_out(size_t len);
    void next_sectors();
    void mode_sense(bool ten);
    void mode_select(bool ten);
};

class IDEATAPICDROMDevice:public IDEDevice {
public:
    IDEATAPICDROMDevice(IDEController *c,unsigned char drive_index,bool _slave,CDROM_Interface *cdrom);
    ~IDEATAPICDROMDevice();
    void writecommand(uint8_t cmd) override;
public:
    std::string id_serial;
    std::string id_firmware_rev;
    std::string id_model;
    unsigned char drive_index;
    Bitu sector_transfer_limit = 16;
    CDROM_Interface *cdrom = NULL;
    CDROM_Interface *getMSCDEXDrive();
    std::vector<CDROM_Interface*> cdrom_swaplist;
    size_t cdrom_swaplist_pos = 0;
    Bitu data_read(Bitu iolen) override; /* read from 1F0h data port from IDE device */
    void data_write(Bitu v,Bitu iolen) override; /* write to 1F0h data port to IDE device */
    virtual void swap_to_next_cd();
    virtual void drop_all_cds();
    virtual void generate_identify_device();
    virtual void generate_mmc_inquiry();
    virtual void prepare_read(Bitu offset,Bitu size);
    virtual void prepare_write(Bitu offset,Bitu size);
    virtual void set_sense(unsigned char SK,unsigned char ASC=0,unsigned char ASCQ=0,unsigned int len=0);
    void set_sense_lba(unsigned char SK,unsigned char ASC,Bitu lba);
    void set_sense_read_error(Bitu lba) { set_sense_lba(0x03,0x11,lba); } /* Medium Error: Unrecovered Read Error */
    Bitu readable_sectors(Bitu lba,Bitu count);
    virtual bool common_spinup_response(bool trigger,bool wait);
    virtual void on_mode_select_io_complete();
    virtual void atapi_io_completion();
    virtual void io_completion();
    virtual void atapi_cmd_completion();
    virtual void on_atapi_busy_time();
    virtual void mechanism_status();
    virtual void read_subchannel();
    virtual void play_audio_msf();
    virtual void pause_resume();
    virtual void play_audio10();
    virtual void mode_sense();
    virtual void read_toc();
    void host_reset_complete() override;
    void set_signature() override;
    /* command completion helpers */
    void atapi_fail();                  /* CHECK CONDITION with the current sense data */
    void atapi_done();                  /* command complete, no data */
    void atapi_data_in(Bitu len);       /* data to the host is in sector[], len bytes (limited by the byte count limit) */
    bool medium_ready_check();          /* sets sense and returns false if there is no disc */
    /* commands added */
    void get_event_status_notification();
    void get_configuration();
    void read_disc_information();
    void read_track_information();
    void set_cd_speed();
    void start_stop_unit();
    /* packet commands of MMC/SFF-8020i, ATA-level features of a packet device */
    bool has_dma() const;
    void execute_device_diagnostic() override;
    void atapi_data_out(Bitu len);
    void read_header();
    void read_format_capacities();
    void get_performance();
    void set_streaming_done();
    void read_buffer();
    void write_buffer_done();
    Bitu play_start = 0,play_len = 0;   /* audio play range of a PLAY/SCAN command */
    bool rmsn_enabled = false,rmsn_mc = false,rmsn_mcr = false; /* Removable Media Status Notification */
    int mwdma_sel = -1,udma_sel = -1;   /* SET FEATURES transfer mode */
    std::vector<uint8_t> cd_buffer;     /* READ/WRITE BUFFER */
    void prevent_allow();
    void inquiry();
    void request_sense();
    void read_capacity();
    /* READ CD: build the requested fields of each sector */
    bool read_cd_begin();               /* parse the command, false if invalid (sense set) */
    bool read_cd_sectors(Bitu lba,Bitu count,Bitu &bytes);
    int  read_cd_sector(Bitu lba,unsigned char *out);   /* bytes written, -1 = error (sense set) */
    /* media change notification */
    void post_media_event(uint8_t code);
    /* drive mechanics: tray, spindle, seek, read rate */
    void mech_init();
    double cd_access(Bitu lba,Bitu n,double t);
    double cd_speed_x(Bitu lba);        /* read speed at this position, 1x = 75 sectors/second */
    void schedule(double at_ms);
public:
    /* READ CD request */
    uint8_t rcd_type = 0;               /* expected sector type, byte 1 bits 4-2 */
    uint8_t rcd_flags = 0;              /* byte 9: sync, header codes, user data, EDC/ECC, error field */
    uint8_t rcd_sub = 0;                /* byte 10: sub-channel selection */
    /* tray, lock, events */
    bool tray_open = false;
    bool tray_moving = false;
    bool locked = false;                /* PREVENT ALLOW MEDIUM REMOVAL */
    uint8_t media_event = 0;            /* pending GET EVENT STATUS NOTIFICATION media event, 0 = none */
    uint8_t power_event = 0;            /* pending power management event */
    uint8_t power_state = 1;            /* 1 active, 2 idle, 3 standby, 4 sleep (as GESN reports it) */
    /* mechanics */
    bool instant = false;               /* [ide] cd-rom instant mode */
    unsigned int max_speed = 8;         /* [ide] cd-rom max speed, in x (150KB/s) */
    unsigned int cur_speed = 8;         /* SET CD SPEED */
    /* read error recovery page (MODE SELECT) */
    uint8_t read_retries = 3;
    bool no_ecc = false;                /* DCR: only the CIRC corrects and reports errors, not the EDC and ECC */
    double tray_time = 1500;
    Bitu head_lba = 0;                  /* position of the optical pickup */
    bool rb_valid = false;              /* read buffer: sectors read ahead after the last read */
    Bitu rb_first = 0,rb_next = 0,rb_limit = 0;
    double rb_time = 0;
public:
    bool mscdex = false; /* if set, attached to MSCDEX subunit */
    bool atapi_to_host;         /* if set, PACKET data transfer is to be read by host */
    double spinup_time;
    double spindown_timeout;
    double cd_insertion_time;
    Bitu host_maximum_byte_count;       /* host maximum byte count during PACKET transfer */
    std::string id_mmc_vendor_id;
    std::string id_mmc_product_id;
    std::string id_mmc_product_rev;
    Bitu TransferLengthRemaining;
    Bitu LBA,LBAnext,TransferLength;
    uint8_t TransferSectorType;
    uint8_t TransferReadCD9;
    Bitu TransferSectorSize;
    int loading_mode;
    bool has_changed;
    double swapped_locked_at = -1e9;    /* PIC_FullIndex() when the disc was changed while the guest had the tray locked */
public:
    unsigned char sense[256];
    Bitu sense_length;
    unsigned char atapi_cmd[12];
    unsigned char atapi_cmd_i,atapi_cmd_total;
    unsigned char sector[512*128];
    uint64_t sector_i,sector_total;
};

class IDEController:public Module_base{
public:
    int IRQ;
    bool int13fakeio;       /* on certain INT 13h calls, force IDE state as if BIOS had carried them out */
    bool int13fakev86io;        /* on certain INT 13h calls in virtual 8086 mode, trigger fake CPU I/O traps */
    bool enable_pio32;      /* enable 32-bit PIO (if disabled, attempts at 32-bit PIO are handled as if two 16-bit I/O) */
    /* a PIIX makes two 16-bit accesses to the data port of a 32-bit one. Its Linux driver relies on that. */
    bool pio32() const { return enable_pio32 || bm != NULL; }
    bool ignore_pio32;      /* if 32-bit PIO enabled, but ignored, writes do nothing, reads return 0xFFFFFFFF */
    bool register_pnp;
    unsigned short alt_io;
    unsigned short base_io;
    unsigned char interface_index;
    IO_ReadHandleObject ReadHandler[8],ReadHandlerAlt[2];
    IO_WriteHandleObject WriteHandler[8],WriteHandlerAlt[2];
public:
    IDEDevice* device[2];       /* IDE devices (master, slave) */
    Bitu select;   /* which is selected */
    bool interrupt_enable;      /* bit 1 of alt (0x3F6) */
    bool host_reset;        /* bit 2 of alt */
    bool hob;               /* bit 7 of alt: read the previous (high order) register contents */
    bool irq_pending;
    /* defaults for CD-ROM emulation */
    double spinup_time;
    double spindown_timeout;
    double cd_insertion_time;
    bool cd_instant;
    int cd_max_speed;
    /* [ide, *] ata standard: 0 = auto (ATA8-ACS with the PCI bus, ATA-3 without), 1-8 = ATA-1 ... ATA8-ACS */
    int ata_standard = 0;
    int ata_level() const { return ata_standard != 0 ? ata_standard : (has_pcibus_enable() ? 8 : 3); }
    /* PCI bus master IDE function (DMA), NULL if there is none */
    class IDEBusMaster *bm = NULL;
    /* SCSI host adapter, if this is a part of a SCSI bus, or USB controller, if it is one of its ports: the drives report
     * to it, there are no IDE registers */
    SCSIHost *scsi = NULL;
    bool usb() const { return interface_index >= IDE_USB_FIRST; }
    unsigned int scsi_id(const IDEDevice *dev) const {
        if (usb()) return USB_DRIVE_ID(interface_index - IDE_USB_FIRST);
        return (interface_index - MAX_IDE_CONTROLLERS) * 2u + (dev->slave ? 1u : 0u);
    }
    /* SATA controller, if this is one of its ports: the drive reports to it, there are no IDE registers */
    SATAHost *sata = NULL;
    unsigned int sata_port() const { return interface_index - (unsigned int)IDE_SATA_FIRST; }
    void drive_changed() {
        if (sata != NULL) sata->DriveChanged(sata_port());
        else if (usb() && scsi != NULL) scsi->TargetChanged(USB_DRIVE_ID(interface_index - IDE_USB_FIRST));
        if (usb()) DOS_EnableDriveIDEMenu(interface_index,0);
    }
    void bm_request(IDEDevice *dev);    /* the device has DMA data ready, or wants data */
    void bm_device_irq();               /* a device on this channel raised its interrupt */
    int cd_tray_time;
    /* defaults for hard disk emulation */
    bool hd_instant;
    int hd_rpm;
    int hd_spinup_time;
public:
    IDEController(Section* configuration,unsigned char index);
    IDEController(Section* configuration,unsigned char index,SCSIHost *scsi_host,SATAHost *sata_host);
    void register_isapnp();
    void install_io_port();
    void check_device_irq();
    ~IDEController();
private:// Sorry, IDE devices and external code don't get to force IDE IRQs anymore
    void raise_irq();
    void lower_irq();
};

const char* ideslot[] = { "Primary", "Secondary", "Tertiary", "Quaternary", "Quinternary","Sexternary", "Septernary", "Octernary" };
const char* master_slave[] = { "Master", "Slave" };

static IDEController* idecontroller[MAX_DRIVE_CONTROLLERS]={};

extern const char *drive_opts[][2];

/* Serial number of a drive. Windows 2000 tells IDE drives of the same model apart by it only: with the same one twice the
 * second drive gets no driver and no drive letter. The place where a drive of this kind usually is has the number without
 * a suffix, so that a guest OS installed before does not take it for a new drive. */
static std::string drive_serial(const char *number,unsigned int index,bool slave,unsigned int usual_index) {
    if (index == usual_index && !slave) return number;
    return std::string(number) + "-" + std::to_string(index * 2u + (slave ? 2u : 1u));
}

/* where a drive is, for messages */
static std::string drive_place(int index,bool slave) {
    if (index >= IDE_USB_FIRST) return "USB port " + std::to_string((index - IDE_USB_FIRST) / USB_MAX_PORTS + 1) + ":" + std::to_string((index - IDE_USB_FIRST) % USB_MAX_PORTS + 1);
    if (index >= IDE_SATA_FIRST) return "SATA port " + std::to_string(index - IDE_SATA_FIRST);
    if (index >= MAX_IDE_CONTROLLERS) return "SCSI ID " + std::to_string((index - MAX_IDE_CONTROLLERS) * 2 + (slave ? 1 : 0));
    return std::string("IDE ") + ideslot[index] + " " + master_slave[slave ? 1 : 0];
}

int IDE_MatchCDROMDrive(char drv) {
	for (unsigned int c=0;c < MAX_IDE_CONTROLLERS;c++) {
		IDEController *cnt = idecontroller[c];
		if (cnt != NULL) {
			for (unsigned int d=0;d < 2;d++) {
				IDEDevice *dev = cnt->device[d];
				if (dev != NULL) {
					if (dev->type == IDE_TYPE_CDROM) {
						IDEATAPICDROMDevice *atapi = reinterpret_cast<IDEATAPICDROMDevice*>(dev);
						if (atapi->drive_index == (unsigned char)(drv - 'A'))
							return (c * 2) + d;
					}
				}
			}
		}
	}

	return -1;
}

static void IDE_DelayedCommand(Bitu pk/*which IDE device*/);
static void IDE_ATA_FillStep(Bitu pk);
static IDEController* GetIDEController(Bitu idx);

/* Is the CD-ROM drive of a DOS drive letter one with "cd-rom instant mode"? For the reads of the BIOS */
bool IDE_CDROMInstantMode(char drv) {
	for (unsigned int c=0;c < MAX_DRIVE_CONTROLLERS;c++) {
		IDEController *cnt = GetIDEController(c);
		if (cnt == NULL) continue;
		for (IDEDevice *dev : cnt->device) {
			if (dev == NULL || dev->type != IDE_TYPE_CDROM) continue;
			const IDEATAPICDROMDevice *atapi = static_cast<const IDEATAPICDROMDevice*>(dev);
			if (atapi->drive_index == (unsigned char)(drv - 'A')) return atapi->instant;
		}
	}

	return false;
}

/* ------------------------------------------------------------------------------------------
 * ATAPI CD-ROM: drive mechanics
 *
 * The drive reads at "cd-rom max speed" (or the lower speed asked for with SET CD SPEED), 1x being
 * 75 sectors per second. Drives up to 12x keep the linear velocity constant, faster drives keep the
 * angular velocity constant and read faster towards the edge of the disc. A seek moves the optical
 * pickup across the disc (about 20ms short, 250ms from edge to edge) and waits half a revolution on
 * average. After a read the drive goes on reading into its buffer, so sequential reads stream at
 * the read speed. The disc spins down when idle and takes "cd-rom spinup time" to spin up again,
 * the tray takes "cd-rom tray time" to open or close.
 * ------------------------------------------------------------------------------------------ */

#define IDE_CD_READ_BUFFER_SECTORS      64u     /* read buffer (128KB) */
#define IDE_CD_READ_RETRIES             3u      /* Read Retry Count of the read error recovery page, by default */
#define IDE_CD_SEEK_MIN_MS              20.0
#define IDE_CD_SEEK_FULL_MS             250.0
#define IDE_CD_COMMAND_MS               1.0     /* command overhead */
#define IDE_CD_MAX_READCD_SECTOR        (2352u + 296u + 96u)

/* the first sector of lba..lba+count-1 the drive could not correct (SectorHasBadEDC), or -1 */
static long atapi_first_bad_sector(CDROM_Interface *cdrom,Bitu lba,Bitu count) {
    if (cdrom == NULL) return -1;
    for (Bitu i=0;i < count;i++) {
        if (cdrom->SectorHasBadEDC((unsigned long)(lba + i))) return (long)(lba + i);
    }
    return -1;
}

/* radius (mm) of the spiral at a sector: 25mm at the start of the program area, 58mm at 74 minutes */
static double cd_radius(Bitu lba) {
    return sqrt(25.0 * 25.0 + (double)lba * ((58.0 * 58.0 - 25.0 * 25.0) / 333000.0));
}

void IDEATAPICDROMDevice::mech_init() {
    instant = controller->cd_instant;
    max_speed = controller->cd_max_speed > 0 ? (unsigned int)controller->cd_max_speed : 8u;
    if (max_speed > 72) max_speed = 72;
    cur_speed = max_speed;
    read_retries = IDE_CD_READ_RETRIES;
    no_ecc = false;
    tray_time = controller->cd_tray_time > 0 ? (double)controller->cd_tray_time : 1500.0;
    head_lba = 0;
    rb_valid = false;
}

double IDEATAPICDROMDevice::cd_speed_x(Bitu lba) {
    if (cur_speed <= 12) return (double)cur_speed;
    return (double)cur_speed * cd_radius(lba) / 58.0;
}

/* READ and READ CD transfer the sectors in front of one that cannot be read, and fail there: the
 * number of sectors for the next data block, at least 1 (the block fails if that is the bad one) */
Bitu IDEATAPICDROMDevice::readable_sectors(Bitu lba,Bitu count) {
    CDROM_Interface *cdrom = getMSCDEXDrive();
    const bool user_data = atapi_cmd[0] == 0x28 || atapi_cmd[0] == 0xA8; /* data tracks only */

    /* a physical drive fails by itself, and each look at its table of contents is a command to it */
    if (cdrom == NULL || cdrom->class_id != CDROM_Interface::INTERFACE_TYPE::ID_IMAGE) return count;
    for (Bitu i=0;i < count;i++) {
        const int mode = cdrom->GetSectorMode((unsigned long)(lba + i));
        if (mode < 0 || (mode == 0 && user_data) || (!no_ecc && cdrom->SectorHasBadEDC((unsigned long)(lba + i))))
            return i != 0 ? i : 1;
    }
    return count;
}

/* time at which n sectors from lba have been read, the access starting at time t */
double IDEATAPICDROMDevice::cd_access(Bitu lba,Bitu n,double t) {
    if (instant || faked_command) {
        head_lba = lba + n;
        return t;
    }

    const double sector_ms = 1000.0 / (75.0 * cd_speed_x(lba));

    /* an uncorrectable sector (bad EDC in the image) in the range: the drive gets to it as usual,
     * then tries to read it once more per retry of the read error recovery page, each time
     * jumping back a track and waiting a revolution for the sector to come around, and gives up
     * (the command fails there). The read-ahead stops at the sector too. */
    const long bad = (n != 0 && !no_ecc) ? atapi_first_bad_sector(getMSCDEXDrive(),lba,n) : -1;
    if (bad >= 0) {
        const Bitu good = (Bitu)bad - lba;
        const double r = cd_radius((Bitu)bad);
        if (rb_valid && lba >= rb_first && lba <= rb_limit) {
            const double avail = rb_time + ((double)(Bitu)bad - (double)rb_next) * sector_ms;
            if (avail > t) t = avail;
        }
        else {
            const double rh = cd_radius(head_lba);
            t += IDE_CD_SEEK_MIN_MS + (IDE_CD_SEEK_FULL_MS - IDE_CD_SEEK_MIN_MS) * sqrt(fabs(cd_radius(lba) - rh) / 33.0);
            t += 2.0 * 3.14159265358979 * (cur_speed <= 12 ? cd_radius(lba) : 58.0) / (1300.0 * cur_speed) * 1000.0 * 0.5;
            t += good * sector_ms;
        }
        const double rev_ms = 2.0 * 3.14159265358979 * (cur_speed <= 12 ? r : 58.0) / (1300.0 * cur_speed) * 1000.0;
        t += (1u + read_retries) * rev_ms + read_retries * IDE_CD_SEEK_MIN_MS;
        head_lba = (Bitu)bad + 1u;
        rb_valid = false;
        return t;
    }

    /* in the read buffer, or being read into it now: no seek, the buffer keeps filling */
    if (rb_valid && lba >= rb_first && lba <= rb_limit && lba + n <= rb_limit + n) {
        double avail = rb_time + ((double)(lba + n) - (double)rb_next) * sector_ms;
        if (avail < t) avail = t;
        if (lba + n + IDE_CD_READ_BUFFER_SECTORS > rb_limit) rb_limit = lba + n + IDE_CD_READ_BUFFER_SECTORS;
        head_lba = lba + n;
        return avail;
    }

    const double r = cd_radius(lba),rh = cd_radius(head_lba);
    t += IDE_CD_SEEK_MIN_MS + (IDE_CD_SEEK_FULL_MS - IDE_CD_SEEK_MIN_MS) * sqrt(fabs(r - rh) / 33.0);

    /* half a revolution on average for the sector to come around (1x = 1.3m/s) */
    const double rev_ms = 2.0 * 3.14159265358979 * (cur_speed <= 12 ? r : 58.0) / (1300.0 * cur_speed) * 1000.0;
    t += rev_ms * 0.5;

    t += n * sector_ms;
    head_lba = lba + n;

    rb_valid = true;
    rb_first = lba;
    rb_next = lba + n;
    rb_time = t;
    rb_limit = lba + n + IDE_CD_READ_BUFFER_SECTORS;
    return t;
}

void IDEATAPICDROMDevice::schedule(double at_ms) {
    const unsigned int pk = IDEEventPack(controller->interface_index,slave?1u:0u).get();
    double d = at_ms - PIC_FullIndex();

    if (faked_command) d = 0.000001;
    else if (d < 0.00001) d = 0.00001;

    PIC_RemoveSpecificEvents(IDE_DelayedCommand,pk);
    PIC_AddEvent(IDE_DelayedCommand,d,pk);
}

/* ------------------------------------------------------------------------------------------
 * CD-ROM sector encoding (ECMA-130): EDC (CRC-32) and the Reed-Solomon P and Q parity of
 * Mode 1 and Mode 2 Form 1 sectors, the Q sub-channel CRC. Used to give READ CD the raw
 * fields of sectors from images that only have the user data.
 * ------------------------------------------------------------------------------------------ */

static uint8_t cd_ecc_f_lut[256];
static uint8_t cd_ecc_b_lut[256];
static uint32_t cd_edc_lut[256];
static bool cd_lut_init = false;

static void cd_init_luts(void) {
    if (cd_lut_init) return;
    for (unsigned int i=0;i < 256;i++) {
        const unsigned int j = (i << 1u) ^ ((i & 0x80u) ? 0x11Du : 0u);
        cd_ecc_f_lut[i] = (uint8_t)j;
        cd_ecc_b_lut[i ^ j] = (uint8_t)i;
        uint32_t edc = i;
        for (unsigned int k=0;k < 8;k++) edc = (edc >> 1u) ^ ((edc & 1u) ? 0xD8018001u : 0u);
        cd_edc_lut[i] = edc;
    }
    cd_lut_init = true;
}

static uint32_t cd_edc(const uint8_t *src,size_t size) {
    uint32_t edc = 0;
    while (size--) edc = (edc >> 8u) ^ cd_edc_lut[(edc ^ (*src++)) & 0xFFu];
    return edc;
}

static void cd_ecc_block(const uint8_t *src,unsigned int major_count,unsigned int minor_count,
    unsigned int major_mult,unsigned int minor_inc,uint8_t *dest) {
    const unsigned int size = major_count * minor_count;
    for (unsigned int major=0;major < major_count;major++) {
        unsigned int index = (major >> 1u) * major_mult + (major & 1u);
        uint8_t ecc_a = 0,ecc_b = 0;
        for (unsigned int minor=0;minor < minor_count;minor++) {
            const uint8_t temp = src[index];
            index += minor_inc;
            if (index >= size) index -= size;
            ecc_a ^= temp;
            ecc_b ^= temp;
            ecc_a = cd_ecc_f_lut[ecc_a];
        }
        ecc_a = cd_ecc_b_lut[cd_ecc_f_lut[ecc_a] ^ ecc_b];
        dest[major] = ecc_a;
        dest[major + major_count] = ecc_a ^ ecc_b;
    }
}

/* P and Q parity, over the header (zero for Mode 2) and data */
static void cd_ecc(uint8_t *sector,bool zero_address) {
    uint8_t address[4];
    if (zero_address) {
        memcpy(address,sector + 12,4);
        memset(sector + 12,0,4);
    }
    cd_ecc_block(sector + 0xC,86,24,2,86,sector + 0x81C);
    cd_ecc_block(sector + 0xC,52,43,86,88,sector + 0x8C8);
    if (zero_address) memcpy(sector + 12,address,4);
}

static uint8_t cd_bcd(unsigned int v) {
    return (uint8_t)(((v / 10u) << 4u) | (v % 10u));
}

/* sync and header of a data sector */
void CDROM_SectorHeader(uint8_t *raw,unsigned long lba,uint8_t mode) {
    const Bitu a = lba + 150u;
    raw[0] = 0x00;
    memset(raw + 1,0xFF,10);
    raw[11] = 0x00;
    raw[12] = cd_bcd((unsigned int)(a / (75u * 60u)));
    raw[13] = cd_bcd((unsigned int)((a / 75u) % 60u));
    raw[14] = cd_bcd((unsigned int)(a % 75u));
    raw[15] = mode;
}

/* a complete raw Mode 1 sector, or Mode 2 Form 1 sector (data sub-header), from the 2048 bytes of user data */
void CDROM_EncodeSector(uint8_t *raw,unsigned long lba,const uint8_t *data,bool mode2) {
    cd_init_luts();
    memset(raw,0,2352);
    if (!mode2) {
        CDROM_SectorHeader(raw,lba,1);
        memcpy(raw + 16,data,2048);
        const uint32_t edc = cd_edc(raw,0x810);
        host_writed(raw + 0x810,edc);
        cd_ecc(raw,false);
    }
    else {
        CDROM_SectorHeader(raw,lba,2);
        /* sub-header (twice): file 0, channel 0, submode data, coding 0 */
        raw[18] = raw[22] = 0x08;
        memcpy(raw + 24,data,2048);
        const uint32_t edc = cd_edc(raw + 0x10,0x808);
        host_writed(raw + 0x818,edc);
        cd_ecc(raw,true);
    }
}


/* CRC-16 of the Q sub-channel (x^16 + x^12 + x^5 + 1, inverted) */
static uint16_t cd_q_crc(const uint8_t *q) {
    uint16_t crc = 0;
    for (unsigned int i=0;i < 10;i++) {
        crc ^= (uint16_t)q[i] << 8u;
        for (unsigned int b=0;b < 8;b++) crc = (crc & 0x8000u) ? (uint16_t)((crc << 1u) ^ 0x1021u) : (uint16_t)(crc << 1u);
    }
    return (uint16_t)~crc;
}

/* ------------------------------------------------------------------------------------------
 * ATAPI CD-ROM: spin up, spin down, CD insertion
 * ------------------------------------------------------------------------------------------ */

static void IDE_ATAPI_SpinDown(Bitu pk/*which IDE device*/) {
	IDEEventPack ep(pk);
	const unsigned int idx = ep.interface();
	const unsigned int devidx = ep.device();

	IDEController *ctrl = GetIDEController(idx);
	if (ctrl == NULL) return;

	IDEDevice *dev = ctrl->device[devidx];
	if (dev == NULL) return;

	if (dev->type == IDE_TYPE_HDD) {
	}
	else if (dev->type == IDE_TYPE_CDROM) {
		IDEATAPICDROMDevice *atapi = (IDEATAPICDROMDevice*)dev;

		if (atapi->loading_mode == LOAD_DISC_READIED || atapi->loading_mode == LOAD_READY) {
			/* not while playing audio */
			CDROM_Interface *cdrom = atapi->getMSCDEXDrive();
			bool playing = false,pause = false;
			if (cdrom != NULL && cdrom->GetAudioStatus(playing,pause) && playing && !pause) {
				PIC_AddEvent(IDE_ATAPI_SpinDown,atapi->spindown_timeout/*ms*/,pk);
				return;
			}

			atapi->loading_mode = LOAD_IDLE;
			atapi->rb_valid = false;
			LOG(LOG_MISC,LOG_DEBUG)("ATAPI CD-ROM: spinning down");
		}
	}
	else {
		LOG_MSG("Unknown ATAPI spinup callback\n");
	}
}

static void IDE_ATAPI_SpinUpComplete(Bitu pk/*which IDE device*/);

static void IDE_ATAPI_CDInsertion(Bitu pk/*which IDE device*/) {
	IDEEventPack ep(pk);
	const unsigned int idx = ep.interface();
	const unsigned int devidx = ep.device();

	IDEController *ctrl = GetIDEController(idx);
	if (ctrl == NULL) return;

	IDEDevice *dev = ctrl->device[devidx];
	if (dev == NULL) return;

	if (dev->type == IDE_TYPE_HDD) {
	}
	else if (dev->type == IDE_TYPE_CDROM) {
		IDEATAPICDROMDevice *atapi = (IDEATAPICDROMDevice*)dev;

		if (atapi->loading_mode == LOAD_INSERT_CD) {
			atapi->loading_mode = LOAD_DISC_LOADING;
			atapi->tray_open = false;
			LOG(LOG_MISC,LOG_DEBUG)("ATAPI CD-ROM: insert CD to loading");
			PIC_RemoveSpecificEvents(IDE_ATAPI_SpinDown,pk);
			PIC_RemoveSpecificEvents(IDE_ATAPI_CDInsertion,pk);
			PIC_AddEvent(IDE_ATAPI_SpinUpComplete,atapi->instant ? 0.01 : atapi->spinup_time/*ms*/,pk);
		}
	}
	else {
		LOG_MSG("Unknown ATAPI spinup callback\n");
	}
}

static void IDE_ATAPI_SpinUpComplete(Bitu pk/*which IDE device*/) {
	IDEEventPack ep(pk);
	const unsigned int idx = ep.interface();
	const unsigned int devidx = ep.device();

	IDEController *ctrl = GetIDEController(idx);
	if (ctrl == NULL) return;

	IDEDevice *dev = ctrl->device[devidx];
	if (dev == NULL) return;

	if (dev->type == IDE_TYPE_HDD) {
	}
	else if (dev->type == IDE_TYPE_CDROM) {
		IDEATAPICDROMDevice *atapi = (IDEATAPICDROMDevice*)dev;

		if (atapi->loading_mode == LOAD_DISC_LOADING) {
			atapi->loading_mode = LOAD_DISC_READIED;
			LOG(LOG_MISC,LOG_DEBUG)("ATAPI CD-ROM: spinup complete");
			/* media change notification: a new disc is ready */
			if (atapi->has_changed) atapi->post_media_event(0x02/*NewMedia*/);
			PIC_RemoveSpecificEvents(IDE_ATAPI_SpinDown,pk);
			PIC_RemoveSpecificEvents(IDE_ATAPI_CDInsertion,pk);
			PIC_AddEvent(IDE_ATAPI_SpinDown,atapi->spindown_timeout/*ms*/,pk);
		}
	}
	else {
		LOG_MSG("Unknown ATAPI spinup callback\n");
	}
}

void IDEATAPICDROMDevice::post_media_event(uint8_t code) {
    /* Removable Media Status Notification: GET MEDIA STATUS reports these too */
    if (rmsn_enabled) {
        if (code == 0x01/*EjectRequest*/) rmsn_mcr = true;
        if (code == 0x02/*NewMedia*/) rmsn_mc = true;
    }
    /* a NewMedia event is more important than a removal before it */
    if (media_event == 0 || code == 0x02/*NewMedia*/ || code == 0x01/*EjectRequest*/) media_event = code;
}

/* returns "true" if command should proceed as normal, "false" if sense data was set and command should not proceed.
 * this function helps to enforce virtual "spin up" and "ready" delays. */
bool IDEATAPICDROMDevice::common_spinup_response(bool trigger,bool wait) {
	const unsigned int pk = IDEEventPack(controller->interface_index,slave?1u:0u).get();

	/* the tray is open: no disc */
	if (tray_open) {
		set_sense(/*SK=*/0x02,/*ASC=*/0x3A,/*ASCQ=*/0x02); /* Medium Not Present - Tray Open */
		return false;
	}

	if (loading_mode == LOAD_IDLE) {
		if (trigger) {
			LOG(LOG_MISC,LOG_DEBUG)("ATAPI CD-ROM: triggered to spin up from idle");
			loading_mode = LOAD_DISC_LOADING;
			PIC_RemoveSpecificEvents(IDE_ATAPI_SpinDown,pk);
			PIC_RemoveSpecificEvents(IDE_ATAPI_CDInsertion,pk);
			PIC_AddEvent(IDE_ATAPI_SpinUpComplete,instant ? 0.01 : spinup_time/*ms*/,pk);
		}
	}
	else if (loading_mode == LOAD_READY) {
		if (trigger) {
			PIC_RemoveSpecificEvents(IDE_ATAPI_SpinDown,pk);
			PIC_RemoveSpecificEvents(IDE_ATAPI_CDInsertion,pk);
			PIC_AddEvent(IDE_ATAPI_SpinDown,spindown_timeout/*ms*/,pk);
		}
	}

	/* if the CD-ROM drive has mounted the empty drive, then ALWAYS return Medium Not Present */
	CDROM_Interface *cdrom = getMSCDEXDrive();
	if (cdrom == NULL || cdrom->class_id == CDROM_Interface::INTERFACE_TYPE::ID_FAKE) {
		/* the guest is told once that the disc went away (unit attention), then that there is none */
		if (has_changed) {
			has_changed = false;
			set_sense(/*SK=*/0x06,/*ASC=*/0x28,/*ASCQ=*/0x00); /* Not Ready to Ready change, medium may have changed */
			return false;
		}
		set_sense(/*SK=*/0x02,/*ASC=*/0x3A,/*ASCQ=*/0x01); /* Medium Not Present - Tray Closed */
		return false;
	}

	switch (loading_mode) {
		case LOAD_NO_DISC:
		case LOAD_INSERT_CD:
			set_sense(/*SK=*/0x02,/*ASC=*/0x3A,/*ASCQ=*/0x01); /* Medium Not Present - Tray Closed */
			return false;
		case LOAD_DISC_LOADING:
			if (has_changed && !wait/*if command will block until LOADING complete*/) {
				set_sense(/*SK=*/0x02,/*ASC=*/0x04,/*ASCQ=*/0x01); /* Medium is becoming available */
				return false;
			}
			break;
		case LOAD_DISC_READIED:
			loading_mode = LOAD_READY;
			if (has_changed) {
				if (trigger) has_changed = false;
				set_sense(/*SK=*/0x06,/*ASC=*/0x28,/*ASCQ=*/0x00); /* UNIT ATTENTION: Not Ready to Ready change, medium may have changed */
				return false;
			}
			break;
		case LOAD_IDLE:
		case LOAD_READY:
			break;
		default:
			abort();
	}

	return true;
}

/* ------------------------------------------------------------------------------------------
 * ATAPI CD-ROM: command completion helpers
 * ------------------------------------------------------------------------------------------ */

/* CHECK CONDITION: the error register has the sense key (and ABRT), the host reads the details with REQUEST SENSE */
void IDEATAPICDROMDevice::atapi_fail() {
    count = 0x03;
    state = IDE_DEV_READY;
    feature = (uint16_t)(((sense[2] & 0xFu) << 4u) | 0x04u);
    status = IDE_STATUS_DRIVE_READY|IDE_STATUS_ERROR;
    sector_total = 0;
    TransferLength = 0;
    TransferLengthRemaining = 0;
    lba[1] = lba[2] = 0;
    raise_irq();
    allow_writing = true;
}

void IDEATAPICDROMDevice::atapi_done() {
    count = 0x03;
    state = IDE_DEV_READY;
    feature = 0x00;
    status = IDE_STATUS_DRIVE_READY|IDE_STATUS_DRIVE_SEEK_COMPLETE;
    sector_total = 0;
    lba[1] = lba[2] = 0;
    raise_irq();
    allow_writing = true;
}

/* data for the host is in sector[]: limited by the byte count the host asked for */
void IDEATAPICDROMDevice::atapi_data_in(Bitu len) {
    if (!dma_cmd && len > host_maximum_byte_count) len = host_maximum_byte_count & ~((Bitu)1u);
    if (len == 0) {
        atapi_done();
        return;
    }
    prepare_read(0,len);
    feature = 0x00;
    count = 0x02; /* data for computer */
    state = IDE_DEV_DATA_READ;
    status = IDE_STATUS_DRIVE_READY|IDE_STATUS_DRQ|IDE_STATUS_DRIVE_SEEK_COMPLETE;
    /* ATAPI protocol also says we write back into LBA 23:8 what we're going to transfer in the block */
    lba[2] = sector_total >> 8;
    lba[1] = sector_total;
    allow_writing = true;
    data_phase_ready();
}

bool IDEATAPICDROMDevice::medium_ready_check() {
    CDROM_Interface *cdrom = getMSCDEXDrive();
    if (tray_open) {
        set_sense(0x02,0x3A,0x02);
        return false;
    }
    if (cdrom == NULL || cdrom->class_id == CDROM_Interface::INTERFACE_TYPE::ID_FAKE) {
        set_sense(0x02,0x3A,0x01);
        return false;
    }
    return true;
}

/* sectors on the disc (up to the lead-out) */
static Bitu atapi_capacity(CDROM_Interface *cdrom) {
    int first,last;
    TMSF leadOut;
    if (cdrom == NULL || !cdrom->GetAudioTracks(first,last,leadOut)) return 0;
    const Bitu f = ((Bitu)leadOut.min * 60u + leadOut.sec) * 75u + leadOut.fr;
    return f >= 150u ? f - 150u : 0u;
}

void IDEATAPICDROMDevice::read_subchannel() {
//  unsigned char Format = atapi_cmd[2] & 0xF;
//  unsigned char Track = atapi_cmd[6];
    unsigned char paramList = atapi_cmd[3];
    unsigned char attr,track,index;
    bool SUBQ = !!(atapi_cmd[2] & 0x40);
    bool TIME = !!(atapi_cmd[1] & 2);
    unsigned int AllocationLength = ((unsigned int)atapi_cmd[7] << 8) + atapi_cmd[8];
    unsigned char *write;
    unsigned char astat;
    bool playing,pause;
    TMSF rel,abs;

    memset(sector,0,48);

    CDROM_Interface *cdrom = getMSCDEXDrive();
    if (cdrom == NULL) {
        prepare_read(0,MIN(4u,AllocationLength));
        return;
    }

    if (paramList == 0 || paramList > 3) {
        set_sense(0x05,0x24); /* Invalid Field in CDB */
        sector_total = 0;
        return;
    }

    if (!cdrom->GetAudioStatus(playing,pause))
        playing = pause = false;

    if (playing)
        astat = pause ? 0x12 : 0x11;
    else
        astat = 0x13;

    write = sector;
    *write++ = 0x00;
    *write++ = astat;/* AUDIO STATUS */
    *write++ = 0x00;/* SUBCHANNEL DATA LENGTH */
    *write++ = 0x00;

    if (SUBQ) {
        if (paramList == 2) {
            /* Media Catalog Number: not on these discs (MCVAL=0) */
            *write++ = 0x02;
            write += 3;
            *write++ = 0x00;
            write += 15;
        }
        else if (paramList == 3) {
            /* ISRC: not on these discs (TCVAL=0) */
            *write++ = 0x03;
            *write++ = 0x00;
            *write++ = atapi_cmd[6];
            *write++ = 0x00;
            *write++ = 0x00;
            write += 15;
        }
        else {
            /* get current subchannel position */
            if (!cdrom->GetAudioSub(attr,track,index,rel,abs)) {
                attr = 0x40;
                track = index = 1;
                rel.min = rel.sec = rel.fr = 0;
                abs.min = 0; abs.sec = 2; abs.fr = 0;
            }

            *write++ = 0x01;    /* subchannel data format code */
            *write++ = (attr >> 4) | 0x10;  /* ADR/CONTROL */
            *write++ = track;
            *write++ = index;
            if (TIME) {
                *write++ = 0x00;
                *write++ = abs.min;
                *write++ = abs.sec;
                *write++ = abs.fr;
                *write++ = 0x00;
                *write++ = rel.min;
                *write++ = rel.sec;
                *write++ = rel.fr;
            }
            else {
                uint32_t sec;

                sec = (abs.min*60u*75u)+(abs.sec*75u)+abs.fr - 150u;
                *write++ = (unsigned char)(sec >> 24u);
                *write++ = (unsigned char)(sec >> 16u);
                *write++ = (unsigned char)(sec >> 8u);
                *write++ = (unsigned char)(sec >> 0u);

                sec = (rel.min*60u*75u)+(rel.sec*75u)+rel.fr;
                *write++ = (unsigned char)(sec >> 24u);
                *write++ = (unsigned char)(sec >> 16u);
                *write++ = (unsigned char)(sec >> 8u);
                *write++ = (unsigned char)(sec >> 0u);
            }
        }
    }

    {
        unsigned int x = (unsigned int)(write-sector) - 4;
        sector[2] = x >> 8;
        sector[3] = x;
    }

    prepare_read(0,MIN(MIN((unsigned int)(write-sector),(unsigned int)host_maximum_byte_count),AllocationLength));
}

void IDEATAPICDROMDevice::mechanism_status() {
    unsigned int AllocationLength = ((unsigned int)atapi_cmd[8] << 8) + atapi_cmd[9];
    unsigned char *write;
    bool playing = false,pause = false;

    CDROM_Interface *cdrom = getMSCDEXDrive();
    if (cdrom != NULL) cdrom->GetAudioStatus(playing,pause);

    write = sector;

    /* MECHANISM STATUS PARAMETER LIST */
    /* - Status Header */
    /* - Slot Table(s) */

    /* Status Header */
    *write++ = 0x00; // fault=0 changerstate=0 currentslot=0
    *write++ = (unsigned char)(((playing && !pause) ? 1u : 0u) << 5u) /* mechanism state: idle or playing audio */ | (tray_open ? 0x10 : 0x00)/*door open*/;
    *write++ = (unsigned char)(head_lba >> 16u); // current LBA
    *write++ = (unsigned char)(head_lba >> 8u);
    *write++ = (unsigned char)head_lba;
    *write++ = 0x00; // number of slots available = 0
    *write++ = 0x00; // length of slot table(s)
    *write++ = 0x00; // .

    /* Slot table(s) */
    // None, we're not emulating ourselves as a CD changer.

    // TODO: Actually this command might be a neat way to expose the CD-ROM
    //       "swap chain" the user might have set up with IMGMOUNT before
    //       booting the guest OS. If enabled, we should report each and
    //       every ISO image like we're a CD changer. :)

    prepare_read(0,MIN(MIN((unsigned int)(write-sector),(unsigned int)host_maximum_byte_count),AllocationLength));
}

/* MODE SENSE (6) and (10). Page control: current, changeable (none are), default, saved (not supported) */
void IDEATAPICDROMDevice::mode_sense() {
    const bool ten = (atapi_cmd[0] == 0x5A);
    const unsigned char PC = atapi_cmd[2] >> 6;
    const unsigned char PAGE = atapi_cmd[2] & 0x3F;
    const unsigned int AllocationLength = ten ? (((unsigned int)atapi_cmd[7] << 8) + atapi_cmd[8]) : atapi_cmd[4];
    /* a SCSI drive returns a block descriptor (number of blocks 0 = all, block length) unless it is told not to (DBD) */
    const unsigned int bdlen = (controller->scsi != NULL && !(atapi_cmd[1] & 0x08)) ? 8u : 0u;
    const unsigned int hdr = (ten ? 8u : 4u) + bdlen;
    unsigned char *write;
    unsigned int x;
    bool found = false;

    if (PC == 3) {
        set_sense(0x05,0x39); /* Saving Parameters Not Supported */
        sector_total = 0;
        return;
    }

    memset(sector,0,512);
    write = sector + hdr;

    /* NTS: MMC-3 Table 342 says that BLOCK DESCRIPTOR LENGTH is zero, where it would be 8 for legacy units */

    auto page_begin = [&](unsigned char code,unsigned char len) -> unsigned char * {
        unsigned char *p = write;
        p[0] = code;
        p[1] = len;
        write += 2u + len;
        found = true;
        return p + 2;
    };

    if (PAGE == 0x01 || PAGE == 0x3F) { /* Read error recovery MMC-3 Section 6.3.4 table 344 */
        unsigned char *p = page_begin(0x01,10);
        /* +2 TB, RC, PER, DTE (always 0) and DCR, +3 Read Retry Count; PC 1: which can be changed, 2: defaults */
        p[0] = (PC == 1 || (PC == 0 && no_ecc)) ? 0x01 : 0x00;
        p[1] = (PC == 1) ? 0xFF : ((PC == 2) ? IDE_CD_READ_RETRIES : read_retries);
    }
    if (PAGE == 0x0D || PAGE == 0x3F) { /* CD device parameters */
        unsigned char *p = page_begin(0x0D,6);
        if (PC != 1) {
            p[1] = 0x0D;                /* +3 inactivity timer multiplier */
            p[3] = 60;                  /* +4 S units per M unit */
            p[5] = 75;                  /* +6 F units per S unit */
        }
    }
    if (PAGE == 0x0E || PAGE == 0x3F) { /* CD-ROM audio control MMC-3 Section 6.3.7 table 354 */
        unsigned char *p = page_begin(0x0E,14);
        if (PC != 1) {
            p[0] = 0x04;                /* +2 Reserved|IMMED=1|SOTC=0|Reserved */
            p[5] = 75;                  /* +7 Obsolete (75) */
            p[6] = 0x01;                /* +8 output port 0 selection (0001b = channel 0) */
            p[7] = 0xFF;                /* +9 output port 0 volume (0xFF = 0dB atten.) */
            p[8] = 0x02;                /* +10 output port 1 selection (0010b = channel 1) */
            p[9] = 0xFF;                /* +11 output port 1 volume (0xFF = 0dB atten.) */
        }
    }
    if (PAGE == 0x2A || PAGE == 0x3F) { /* CD-ROM mechanical status MMC-3 Section 6.3.11 table 361 */
        unsigned char *p = page_begin(0x2A,20);
        if (PC != 1) {
            /* Windows XP and Vista use DMA only for a drive that reads DVDs or writes, according to this page.
             * (XP does not ask for it while its Setup runs and uses PIO for every CD-ROM drive then.)
             * DVD-ROM drives came with ATA/ATAPI-4. */
            p[0] = (unsigned char)(0x07 | (ata_level() >= 4 ? 0x08 : 0x00)); /* +2 DVD-RAM read|DVD-R read|DVD-ROM read|Method 2|CD-RW read|CD-R read */
            p[1] = 0x00;    /* +3 (no writing) */
            p[2] = 0x71;    /* +4 Multisession|Mode 2 form 2|Mode 2 form 1|Audio play */
            p[3] = 0x1F;    /* +5 C2 Pointers|R-W deinterleaved|R-W supported|CDDA accurate|CDDA support */
            p[4] = (unsigned char)(0x29 | (locked ? 0x02 : 0x00)); /* +6 Loading mechanism tray|Eject|Lock state|Lock */
            p[5] = 0x03;    /* +7 Separate channel mute|Separate volume levels */

            x = 176 * max_speed;        /* +8 maximum speed supported in kB/s (obsolete in MMC-3) */
            p[6] = x >> 8; p[7] = x;
            x = 256;                    /* +10 Number of volume levels supported */
            p[8] = x >> 8; p[9] = x;
            x = 128;                    /* +12 buffer size supported by drive in kB */
            p[10] = x >> 8; p[11] = x;
            x = 176 * cur_speed;        /* +14 current read speed selected in kB/s (obsolete in MMC-3) */
            p[12] = x >> 8; p[13] = x;
        }
    }

    if (bdlen != 0) {
        sector[ten ? 7 : 3] = (unsigned char)bdlen;
        sector[hdr - 2u] = 2048u >> 8u;
        if (PAGE == 0x00) found = true; /* only the header and block descriptor */
    }

    if (!found) {
        LOG(LOG_MISC,LOG_DEBUG)("ATAPI: MODE SENSE on page 0x%02x not supported",PAGE);
        set_sense(0x05,0x24); /* Invalid Field in CDB */
        sector_total = 0;
        return;
    }

    /* mode parameter header: data length */
    x = (unsigned int)(write-sector) - (ten ? 2u : 1u);
    if (ten) {
        sector[0] = (unsigned char)(x >> 8u);
        sector[1] = (unsigned char)x;
    }
    else {
        sector[0] = (unsigned char)x;
    }

    prepare_read(0,MIN(MIN((unsigned int)(write-sector),(unsigned int)host_maximum_byte_count),AllocationLength));
}

void IDEATAPICDROMDevice::pause_resume() {
    bool Resume = !!(atapi_cmd[8] & 1);

    CDROM_Interface *cdrom = getMSCDEXDrive();
    if (cdrom == NULL) {
        sector_total = 0;
        return;
    }

    cdrom->PauseAudio(Resume);
}

void IDEATAPICDROMDevice::play_audio_msf() {
    uint32_t start_lba,end_lba;

    CDROM_Interface *cdrom = getMSCDEXDrive();
    if (cdrom == NULL) {
        sector_total = 0;
        return;
    }

    if (atapi_cmd[3] == 0xFF && atapi_cmd[4] == 0xFF && atapi_cmd[5] == 0xFF)
        start_lba = 0xFFFFFFFF;
    else {
        start_lba = (atapi_cmd[3] * 60u * 75u) +
            (atapi_cmd[4] * 75u) +
            atapi_cmd[5];

        if (start_lba >= 150u) start_lba -= 150u; /* LBA sector 0 == M:S:F sector 0:2:0 */
        else start_lba = 0;
    }

    if (atapi_cmd[6] == 0xFF && atapi_cmd[7] == 0xFF && atapi_cmd[8] == 0xFF)
        end_lba = 0xFFFFFFFF;
    else {
        end_lba = (atapi_cmd[6] * 60u * 75u) +
            (atapi_cmd[7] * 75u) +
            atapi_cmd[8];

        if (end_lba >= 150u) end_lba -= 150u; /* LBA sector 0 == M:S:F sector 0:2:0 */
        else end_lba = 0;
    }

    if (start_lba == end_lba) {
        /* The play length field specifies the number of contiguous logical blocks that shall
         * be played. A play length of zero indicates that no audio operation shall occur.
         * This condition is not an error. */
        sector_total = 0;
        return;
    }

    /* LBA 0xFFFFFFFF means start playing wherever the optics of the CD sit */
    if (start_lba != 0xFFFFFFFF) {
        cdrom->PlayAudioSector(start_lba,end_lba - start_lba);
        head_lba = start_lba;
        rb_valid = false;
    }
    else
        cdrom->PauseAudio(true);

    sector_total = 0;
}

void IDEATAPICDROMDevice::play_audio10() {
    uint16_t play_length;
    uint32_t start_lba;

    CDROM_Interface *cdrom = getMSCDEXDrive();
    if (cdrom == NULL) {
        sector_total = 0;
        return;
    }

    start_lba = ((uint32_t)atapi_cmd[2] << 24) +
        ((uint32_t)atapi_cmd[3] << 16) +
        ((uint32_t)atapi_cmd[4] << 8) +
        ((uint32_t)atapi_cmd[5] << 0);

    play_length = ((uint16_t)atapi_cmd[7] << 8) +
        ((uint16_t)atapi_cmd[8] << 0);

    if (play_length == 0) {
        /* The play length field specifies the number of contiguous logical blocks that shall
         * be played. A play length of zero indicates that no audio operation shall occur.
         * This condition is not an error. */
        sector_total = 0;
        return;
    }

    /* LBA 0xFFFFFFFF means start playing wherever the optics of the CD sit */
    if (start_lba != 0xFFFFFFFF) {
        cdrom->PlayAudioSector(start_lba,play_length);
        head_lba = start_lba;
        rb_valid = false;
    }
    else
        cdrom->PauseAudio(true);

    sector_total = 0;
}

void IDE_Eject_unmount(char drive);

void IDEATAPICDROMDevice::read_toc() {
    /* NTS: The SCSI MMC standards say we're allowed to indicate the return data
     *      is longer than it's allocation length. But here's the thing: some MS-DOS
     *      CD-ROM drivers will ask for the TOC but only provide enough room for one
     *      entry (OAKCDROM.SYS) and if we signal more data than its buffer, it will
     *      reject our response and render the CD-ROM drive inaccessible. So to make
     *      this emulation work, we have to cut our response short to the driver's
     *      allocation length */
    unsigned int AllocationLength = ((unsigned int)atapi_cmd[7] << 8) + atapi_cmd[8];
    unsigned char Format = atapi_cmd[2] & 0xF;
    unsigned char Track = atapi_cmd[6];
    bool TIME = !!(atapi_cmd[1] & 2);
    unsigned char *write;
    int first,last,track;
    TMSF leadOut;

    CDROM_Interface *cdrom = getMSCDEXDrive();
    if (cdrom == NULL) {
        set_sense(0x02,0x3A,0x01);
        sector_total = 0;
        return;
    }

    memset(sector,0,8);

    if (!cdrom->GetAudioTracks(first,last,leadOut)) {
        LOG(LOG_MISC,LOG_DEBUG)("ATAPI READ TOC failed to get track info");
        set_sense(0x02,0x3A,0x01);
        sector_total = 0;
        return;
    }

    /* the starting track must exist (or be the lead-out) */
    if (Format == 0 && Track > last && Track != 0xAA) {
        set_sense(0x05,0x24);
        sector_total = 0;
        return;
    }

    /* start 2 bytes out. we'll fill in the data length later */
    write = sector + 2;

    if (Format == 1) { /* Read multisession info */
        unsigned char attr;
        TMSF start;
        const int sessions = cdrom->GetSessionCount();

        *write++ = (unsigned char)1;        /* @+2 first complete session */
        *write++ = (unsigned char)sessions; /* @+3 last complete session */

        /* the first track of the last session */
        {
            int sfirst,slast;
            TMSF slead;
            unsigned char dtype;
            if (sessions > 1 && cdrom->GetSessionInfo(sessions,sfirst,slast,slead,dtype)) first = sfirst;
        }

        if (!cdrom->GetAudioTrackInfo(first,start,attr)) {
            LOG(LOG_MISC,LOG_DEBUG)("ATAPI READ TOC unable to read track %u information",first);
            attr = 0x41; /* ADR=1 CONTROL=4 */
            start.min = 0;
            start.sec = 0;
            start.fr = 0;
        }

        *write++ = 0x00;        /* entry+0 RESERVED */
        *write++ = (attr >> 4) | 0x10;  /* entry+1 ADR=1 CONTROL=4 (DATA) */
        *write++ = (unsigned char)first;/* entry+2 TRACK */
        *write++ = 0x00;        /* entry+3 RESERVED */

        /* then, start address of first track in session */
        if (TIME) {
            *write++ = 0x00;
            *write++ = start.min;
            *write++ = start.sec;
            *write++ = start.fr;
        }
        else {
            uint32_t sec = (start.min*60u*75u)+(start.sec*75u)+start.fr - 150u;
            *write++ = (unsigned char)(sec >> 24u);
            *write++ = (unsigned char)(sec >> 16u);
            *write++ = (unsigned char)(sec >> 8u);
            *write++ = (unsigned char)(sec >> 0u);
        }
    }
    else if (Format == 0) { /* Read table of contents */
        *write++ = (unsigned char)first;    /* @+2 */
        *write++ = (unsigned char)last;     /* @+3 */

        for (track=first;track <= last;track++) {
            unsigned char attr;
            TMSF start;

            if (!cdrom->GetAudioTrackInfo(track,start,attr)) {
                LOG(LOG_MISC,LOG_DEBUG)("ATAPI READ TOC unable to read track %u information",track);
                attr = 0x41; /* ADR=1 CONTROL=4 */
                start.min = 0;
                start.sec = 0;
                start.fr = 0;
            }

            if (track < Track)
                continue;
            if ((write+8) > (sector+AllocationLength))
                break;

            *write++ = 0x00;        /* entry+0 RESERVED */
            *write++ = (attr >> 4) | 0x10; /* entry+1 ADR=1 CONTROL=4 (DATA) */
            *write++ = (unsigned char)track;/* entry+2 TRACK */
            *write++ = 0x00;        /* entry+3 RESERVED */
            if (TIME) {
                *write++ = 0x00;
                *write++ = start.min;
                *write++ = start.sec;
                *write++ = start.fr;
            }
            else {
                uint32_t sec = (start.min*60u*75u)+(start.sec*75u)+start.fr - 150u;
                *write++ = (unsigned char)(sec >> 24u);
                *write++ = (unsigned char)(sec >> 16u);
                *write++ = (unsigned char)(sec >> 8u);
                *write++ = (unsigned char)(sec >> 0u);
            }
        }

        if ((write+8) <= (sector+AllocationLength)) {
            *write++ = 0x00;
            *write++ = 0x14;
            *write++ = 0xAA;/*TRACK*/
            *write++ = 0x00;
            if (TIME) {
                *write++ = 0x00;
                *write++ = leadOut.min;
                *write++ = leadOut.sec;
                *write++ = leadOut.fr;
            }
            else {
                uint32_t sec = (leadOut.min*60u*75u)+(leadOut.sec*75u)+leadOut.fr - 150u;
                *write++ = (unsigned char)(sec >> 24u);
                *write++ = (unsigned char)(sec >> 16u);
                *write++ = (unsigned char)(sec >> 8u);
                *write++ = (unsigned char)(sec >> 0u);
            }
        }
    }
    else if (Format == 2) { /* Read full TOC (raw Q subchannel TOC of the lead-ins), always MSF */
        const int sessions = cdrom->GetSessionCount();

        *write++ = (unsigned char)1;        /* @+2 first complete session */
        *write++ = (unsigned char)sessions; /* @+3 last complete session */

        auto entry = [&](int session,unsigned char adr_ctl,unsigned char point,const TMSF &a,unsigned char zero,const TMSF &p) {
            if ((write+11) > (sector+AllocationLength)) return;
            *write++ = (unsigned char)session;
            *write++ = adr_ctl;
            *write++ = 0x00;                /* TNO */
            *write++ = point;
            *write++ = a.min;
            *write++ = a.sec;
            *write++ = a.fr;
            *write++ = zero;
            *write++ = p.min;
            *write++ = p.sec;
            *write++ = p.fr;
        };
        const TMSF none = {0,0,0};
        for (int s=1;s <= sessions;s++) {
            int sfirst,slast;
            TMSF slead;
            unsigned char dtype;
            if (!cdrom->GetSessionInfo(s,sfirst,slast,slead,dtype)) continue;

            TMSF fstart,lstart;
            unsigned char fattr = 0,lattr = 0;
            if (!cdrom->GetAudioTrackInfo(sfirst,fstart,fattr)) fattr = 0;
            if (!cdrom->GetAudioTrackInfo(slast,lstart,lattr)) lattr = 0;
            const unsigned char fctl = 0x10 | (fattr >> 4), lctl = 0x10 | (lattr >> 4);

            TMSF a0 = {(unsigned char)sfirst,dtype,0};
            TMSF a1 = {(unsigned char)slast,0,0};
            entry(s,fctl,0xA0,none,0,a0);
            entry(s,lctl,0xA1,none,0,a1);
            entry(s,lctl,0xA2,none,0,slead);
            for (int t=sfirst;t <= slast;t++) {
                unsigned char attr;
                TMSF start;
                if (!cdrom->GetAudioTrackInfo(t,start,attr)) continue;
                entry(s,0x10 | (attr >> 4),(unsigned char)t,none,0,start);
            }
            if (s < sessions) {
                /* ADR 5 (multisession) pointers: B0 = start of the next program area (the next
                 * session's first pregap) and the maximum lead-out; C0 (session 1 only) = the
                 * start of the disc's first lead-in, as on recorded CD-R media. */
                int nfirst,nlast;
                TMSF nlead,nstart;
                unsigned char ndtype,nattr;
                if (cdrom->GetSessionInfo(s+1,nfirst,nlast,nlead,ndtype) && cdrom->GetAudioTrackInfo(nfirst,nstart,nattr)) {
                    unsigned int f = ((unsigned int)nstart.min*60u+nstart.sec)*75u+nstart.fr - 150u;
                    TMSF next = {(unsigned char)(f/(75u*60u)),(unsigned char)((f/75u)%60u),(unsigned char)(f%75u)};
                    TMSF maxlead = {79,59,74};
                    entry(s,0x50 | (fattr >> 4),0xB0,next,(unsigned char)(s == 1 ? 2 : 1),maxlead);
                    if (s == 1) {
                        TMSF c0p = {97,26,66};
                        entry(s,0x50 | (fattr >> 4),0xC0,none,0,c0p);
                    }
                }
            }
        }
    }
    else {
        LOG(LOG_MISC,LOG_DEBUG)("ATAPI READ TOC Format=%u not supported",Format);
        set_sense(0x05,0x24);
        sector_total = 0;
        return;
    }

    /* update the TOC data length field */
    {
        unsigned int x = (unsigned int)(write-sector) - 2;
        sector[0] = x >> 8;
        sector[1] = x & 0xFF;
    }

    prepare_read(0,MIN(MIN((unsigned int)(write-sector),(unsigned int)host_maximum_byte_count),AllocationLength));
}

/* when the ATAPI command has been accepted, and the timeout has passed */
void IDEATAPICDROMDevice::on_atapi_busy_time() {
    const unsigned int pk = IDEEventPack(controller->interface_index,slave?1u:0u).get();

    /* if the drive is spinning up, then the command waits */
    if (loading_mode == LOAD_DISC_LOADING) {
        switch (atapi_cmd[0]) {
            case 0x03: /* REQUEST SENSE */
            case 0x12: /* INQUIRY */
            case 0x1A: /* MODE SENSE(6) */
            case 0x5A: /* MODE SENSE(10) */
            case 0x1B: /* START/STOP UNIT */
            case 0x1E: /* PREVENT ALLOW MEDIUM REMOVAL */
            case 0xBD: /* MECHANISM STATUS */
            case 0x15: /* MODE SELECT(6) */
            case 0x55: /* MODE SELECT(10) */
                break; /* do not delay */
            default:
                PIC_RemoveSpecificEvents(IDE_DelayedCommand,pk);
                PIC_AddEvent(IDE_DelayedCommand,instant ? 1 : 100/*ms*/,pk);
                return;
        }
    }
    else if (loading_mode == LOAD_DISC_READIED) {
        switch (atapi_cmd[0]) {
            case 0x03: /* REQUEST SENSE */
            case 0x12: /* INQUIRY */
            case 0x1A: /* MODE SENSE(6) */
            case 0x5A: /* MODE SENSE(10) */
            case 0x1B: /* START/STOP UNIT */
            case 0x1E: /* PREVENT ALLOW MEDIUM REMOVAL */
            case 0xBD: /* MECHANISM STATUS */
            case 0x15: /* MODE SELECT(6) */
            case 0x55: /* MODE SELECT(10) */
                break; /* do not delay */
            default:
                if (!common_spinup_response(/*spin up*/true,/*wait*/false)) {
                    atapi_fail();
                    return;
                }
                break;
        }
    }

    switch (atapi_cmd[0]) {
        case 0x03: /* REQUEST SENSE */
            request_sense();
            break;
        case 0x12: /* INQUIRY */
            inquiry();
            break;
        case 0x1B: /* START/STOP UNIT */
            start_stop_unit();
            break;
        case 0x1E: /* PREVENT ALLOW MEDIUM REMOVAL */
            prevent_allow();
            break;
        case 0x25: /* READ CAPACITY */
            read_capacity();
            break;
        case 0x2B: /* SEEK */
            /* Windows 95's CD player expects the SEEK command to interrupt CD audio playback.
             * In fact it depends on it to the exclusion of commands explicitly standardized to... you know...
             * stop or pause playback. Oh Microsoft, you twits... */
            {
                CDROM_Interface *cdrom = getMSCDEXDrive();
                if (cdrom) {
                    bool playing,pause;

                    if (!cdrom->GetAudioStatus(playing,pause))
                        playing = true;

                    if (playing) {
                        LOG(LOG_MISC,LOG_DEBUG)("ATAPI: Interrupting CD audio playback due to SEEK");
                        cdrom->StopAudio();
                    }
                }
            }
            atapi_done();
            break;
        case 0x28: /* READ(10) */
        case 0xA8: /* READ(12) */
            {
                CDROM_Interface *cdrom = getMSCDEXDrive();
                /* only the first sector can be one that is not in a data track, see readable_sectors() */
                const bool image = cdrom != NULL && cdrom->class_id == CDROM_Interface::INTERFACE_TYPE::ID_IMAGE;
                const int mode = image ? cdrom->GetSectorMode((unsigned long)LBA) : 1;
                if (mode <= 0) {
                    /* Logical Block Address out of range (between two sessions), Illegal Mode For This Track (CD-DA) */
                    set_sense_lba(0x05,mode < 0 ? 0x21 : 0x64,LBA);
                    atapi_fail();
                    break;
                }
                /* a sector the drive cannot correct (bad EDC in the image) fails the read */
                const long bad = no_ecc ? -1 : atapi_first_bad_sector(cdrom,LBA,TransferLength);
                if (bad >= 0) {
                    set_sense_read_error((Bitu)bad);
                    LOG(LOG_MISC,LOG_DEBUG)("ATAPI: READ of %lu sectors at %lu: uncorrectable sector %ld (bad EDC)",
                        (unsigned long)TransferLength,(unsigned long)LBA,bad);
                    atapi_fail();
                    break;
                }
                bool res = (cdrom != NULL ? cdrom->ReadSectorsHost(/*buffer*/sector,false,LBA,TransferLength) : false);
                if (res) {
                    LBAnext = LBA + TransferLength;
                    atapi_data_in(TransferLength*2048);
                }
                else {
                    if (cdrom == NULL || cdrom->class_id == CDROM_Interface::INTERFACE_TYPE::ID_FAKE) {
                        set_sense(/*SK=*/0x02,/*ASC=*/0x3A,/*ASCQ=*/0x01); /* Not Ready: Medium Not Present */
                    }
                    else {
                        set_sense(/*SK=*/0x03,/*ASC=*/0x11); /* Medium Error: Unrecovered Read Error */
                        LOG(LOG_MISC,LOG_DEBUG)("ATAPI: Failed to read %lu sectors at %lu",
                            (unsigned long)TransferLength,(unsigned long)LBA);
                    }
                    atapi_fail();
                }
            }
            break;
        case 0xBE: /* READ CD */
        case 0xB9: /* READ CD MSF */
            {
                Bitu bytes = 0;
                if (read_cd_sectors(LBA,TransferLength,bytes)) {
                    LBAnext = LBA + TransferLength;
                    atapi_data_in(bytes);
                }
                else {
                    atapi_fail();
                }
            }
            break;
        case 0x42: /* READ SUB-CHANNEL */
            read_subchannel();
            if (sense[2] & 0xF) atapi_fail();
            else atapi_data_in(sector_total);
            break;
        case 0x43: /* READ TOC */
            read_toc();
            if (sense[2] & 0xF) atapi_fail();
            else atapi_data_in(sector_total);
            break;
        case 0x45: /* PLAY AUDIO(10) */
            play_audio10();
            atapi_done();
            break;
        case 0x47: /* PLAY AUDIO MSF */
            play_audio_msf();
            atapi_done();
            break;
        case 0x4B: /* PAUSE/RESUME */
            pause_resume();
            atapi_done();
            break;
        case 0x4E: /* STOP PLAY/SCAN */
            {
                CDROM_Interface *cdrom = getMSCDEXDrive();
                if (cdrom) cdrom->StopAudio();
            }
            atapi_done();
            break;
        case 0x51: /* READ DISC INFORMATION */
            read_disc_information();
            atapi_data_in(sector_total);
            break;
        case 0x52: /* READ TRACK INFORMATION */
            read_track_information();
            if (sense[2] & 0xF) atapi_fail();
            else atapi_data_in(sector_total);
            break;
        case 0x15: /* MODE SELECT(6) */
        case 0x55: /* MODE SELECT(10) */
            /* we need the data written first, will act in I/O completion routine */
            {
                unsigned int x;

                if (atapi_cmd[0] == 0x55) x = ((unsigned int)atapi_cmd[7] << 8u) + atapi_cmd[8];
                else x = atapi_cmd[4];

                /* Windows 95 likes to set 0xFFFF here for whatever reason.
                 * Negotiate it down to a maximum of 512 for sanity's sake */
                if (x > 512) x = 512;
                if (x > host_maximum_byte_count) x = (unsigned int)host_maximum_byte_count;
                if (x == 0) {
                    atapi_done();
                    break;
                }
                lba[2] = x >> 8u;
                lba[1] = x;

                prepare_write(0,(x+1u)&(~1u));
            }

            feature = 0x00;
            count = 0x00; /* data from the host */
            state = IDE_DEV_DATA_WRITE;
            status = IDE_STATUS_DRIVE_READY|IDE_STATUS_DRQ|IDE_STATUS_DRIVE_SEEK_COMPLETE;
            allow_writing = true;
            data_phase_ready();
            break;
        case 0x1A: /* MODE SENSE(6) */
        case 0x5A: /* MODE SENSE(10) */
            mode_sense();
            if (sense[2] & 0xF) atapi_fail();
            else atapi_data_in(sector_total);
            break;
        case 0xBD: /* MECHANISM STATUS */
            mechanism_status();
            atapi_data_in(sector_total);
            break;
        case 0x01: /* REZERO UNIT */
        case 0x2F: /* VERIFY(10) */
        case 0xA7: /* SET READ AHEAD */
        case 0x1D: /* SEND DIAGNOSTIC */
            atapi_done();
            break;
        case 0x44: /* READ HEADER */
            read_header();
            break;
        case 0x48: /* PLAY AUDIO TRACK/INDEX */
        case 0x49: /* PLAY TRACK RELATIVE(10) */
        case 0xA5: /* PLAY AUDIO(12) */
        case 0xA9: /* PLAY TRACK RELATIVE(12) */
        case 0xBA: /* SCAN */
            {
                CDROM_Interface *cdrom = getMSCDEXDrive();
                if (cdrom != NULL && play_len != 0) {
                    cdrom->PlayAudioSector((unsigned long)play_start,(unsigned long)play_len);
                    head_lba = play_start;
                    rb_valid = false;
                }
            }
            atapi_done();
            break;
        default:
            LOG_MSG("Unknown ATAPI command after busy wait. Why?\n");
            set_sense(0x05,0x20);
            atapi_fail();
            break;
    }
}

void IDEATAPICDROMDevice::set_sense(unsigned char SK,unsigned char ASC,unsigned char ASCQ,unsigned int len) {
    if (len < 18) len = 18;
    memset(sense,0,len);
    sense_length = len;

    sense[0] = 0x70;    /* RESPONSE CODE */
    sense[2] = SK&0xF;  /* SENSE KEY */
    sense[7] = len - 8;    /* additional sense length */
    sense[12] = ASC;
    sense[13] = ASCQ;
}

/* an error at this sector, which goes in the INFORMATION field */
void IDEATAPICDROMDevice::set_sense_lba(unsigned char SK,unsigned char ASC,Bitu lba) {
    set_sense(SK,ASC);
    sense[0] |= 0x80;   /* VALID: the INFORMATION field holds the LBA */
    sense[3] = (unsigned char)(lba >> 24u);
    sense[4] = (unsigned char)(lba >> 16u);
    sense[5] = (unsigned char)(lba >> 8u);
    sense[6] = (unsigned char)lba;
}


/* REQUEST SENSE: the sense data (up to the allocation length), which is then cleared */
void IDEATAPICDROMDevice::request_sense() {
    const unsigned int AllocationLength = atapi_cmd[4];
    const unsigned int len = MIN((unsigned int)sense_length,AllocationLength);

    memcpy(sector,sense,sense_length);
    set_sense(0);
    atapi_data_in(len);
}

/* INQUIRY: standard data, or vital product data pages 00h (supported pages) and 80h (serial number) */
void IDEATAPICDROMDevice::inquiry() {
    const unsigned int AllocationLength = ((unsigned int)atapi_cmd[3] << 8u) + atapi_cmd[4];
    unsigned int len;

    if (atapi_cmd[1] & 1) {
        memset(sector,0,64);
        sector[0] = 0x05;
        sector[1] = atapi_cmd[2];
        if (atapi_cmd[2] == 0x00) {
            sector[3] = 2;
            sector[4] = 0x00;
            sector[5] = 0x80;
            len = 6;
        }
        else if (atapi_cmd[2] == 0x80) {
            sector[3] = (unsigned char)id_serial.length();
            memcpy(sector + 4,id_serial.c_str(),id_serial.length());
            len = 4u + (unsigned int)id_serial.length();
        }
        else {
            set_sense(0x05,0x24); /* Invalid Field in CDB */
            atapi_fail();
            return;
        }
    }
    else {
        if (atapi_cmd[2] != 0) {
            set_sense(0x05,0x24);
            atapi_fail();
            return;
        }
        generate_mmc_inquiry();
        len = 36;
    }

    atapi_data_in(MIN(len,AllocationLength));
}

void IDEATAPICDROMDevice::read_capacity() {
    const unsigned int secsize = 2048;
    CDROM_Interface *cdrom = getMSCDEXDrive();
    const Bitu cap = atapi_capacity(cdrom);

    /* the address of the last sector */
    const uint32_t sec = cap > 0 ? (uint32_t)(cap - 1u) : 0u;

    sector[0] = sec >> 24u;
    sector[1] = sec >> 16u;
    sector[2] = sec >> 8u;
    sector[3] = sec & 0xFF;
    sector[4] = secsize >> 24u;
    sector[5] = secsize >> 16u;
    sector[6] = secsize >> 8u;
    sector[7] = secsize & 0xFF;
    atapi_data_in(8);
}

/* START STOP UNIT: spin up/down, load/eject, power condition. The time it takes (tray, spin up)
 * passed before this is called, unless IMMED was set. */
void IDEATAPICDROMDevice::start_stop_unit() {
    const unsigned int pk = IDEEventPack(controller->interface_index,slave?1u:0u).get();
    const bool START = !!(atapi_cmd[4] & 0x01);
    const bool LOEJ = !!(atapi_cmd[4] & 0x02);
    const unsigned char POWER = atapi_cmd[4] >> 4u;
    CDROM_Interface *cdrom = getMSCDEXDrive();

    if (POWER != 0) {
        /* power condition: 1 active, 2 idle, 3 standby */
        if (POWER >= 1 && POWER <= 3) {
            power_state = POWER;
            power_event = 0x02; /* power change successful */
            if (POWER == 3 && (loading_mode == LOAD_READY || loading_mode == LOAD_DISC_READIED)) {
                loading_mode = LOAD_IDLE;
                rb_valid = false;
            }
        }
        atapi_done();
        return;
    }

    if (LOEJ) {
        LOG(LOG_MISC,LOG_DEBUG)("ATAPI CD-ROM drive is being asked to %s the media",START ? "LOAD" : "EJECT");

        const double since = PIC_FullIndex() - swapped_locked_at;

        if (!START && since >= 0 && since < 10000) {
            /* the answer to our EjectRequest (Windows does this): it is for the old disc, which is not in the drive any more.
             * The new one stays, to the guest it is inserted now */
            LOG(LOG_MISC,LOG_DEBUG)("The guest lets the disc go that was changed already, the new one stays in the drive");
            swapped_locked_at = -1e9;
            PIC_RemoveSpecificEvents(IDE_ATAPI_SpinDown,pk);
            PIC_RemoveSpecificEvents(IDE_ATAPI_SpinUpComplete,pk);
            PIC_RemoveSpecificEvents(IDE_ATAPI_CDInsertion,pk);
            PIC_AddEvent(IDE_ATAPI_CDInsertion,cd_insertion_time/*ms*/,pk);
            loading_mode = LOAD_INSERT_CD;
            tray_open = false;
            rb_valid = false;
            has_changed = true;
            post_media_event(0x03/*MediaRemoval*/);
        }
        else if (!START) {
            /* the tray opens: the disc is out. Treated as unmounting the drive (an "empty" CD-ROM image) */
            if (cdrom) cdrom->StopAudio();
            LOG(LOG_MISC,LOG_DEBUG)("Interpreting EJECT as a command to unmount the drive (replace with empty image)");
            if (mscdex) IDE_Eject_unmount(drive_index+'A');
            else IDE_CDROM_Eject(controller->interface_index,slave);
            PIC_RemoveSpecificEvents(IDE_ATAPI_SpinDown,pk);
            PIC_RemoveSpecificEvents(IDE_ATAPI_SpinUpComplete,pk);
            PIC_RemoveSpecificEvents(IDE_ATAPI_CDInsertion,pk);
            loading_mode = LOAD_NO_DISC;
            tray_open = true;
            rb_valid = false;
            post_media_event(0x03/*MediaRemoval*/);
        }
        else {
            /* the tray closes, and the disc (if any) spins up */
            tray_open = false;
            cdrom = getMSCDEXDrive();
            if (cdrom != NULL && cdrom->class_id != CDROM_Interface::INTERFACE_TYPE::ID_FAKE &&
                (loading_mode == LOAD_NO_DISC || loading_mode == LOAD_IDLE)) {
                has_changed = true;
                loading_mode = LOAD_DISC_LOADING;
                PIC_RemoveSpecificEvents(IDE_ATAPI_SpinDown,pk);
                PIC_RemoveSpecificEvents(IDE_ATAPI_SpinUpComplete,pk);
                PIC_AddEvent(IDE_ATAPI_SpinUpComplete,instant ? 0.01 : spinup_time/*ms*/,pk);
            }
        }
    }
    else if (START) {
        LOG(LOG_MISC,LOG_DEBUG)("ATAPI CD-ROM drive is being asked to START the media");
        /* the disc spins up (the time it takes passed already, unless IMMED) */
        if (loading_mode == LOAD_IDLE) {
            if (atapi_cmd[1] & 1) {
                loading_mode = LOAD_DISC_LOADING;
                PIC_RemoveSpecificEvents(IDE_ATAPI_SpinUpComplete,pk);
                PIC_AddEvent(IDE_ATAPI_SpinUpComplete,instant ? 0.01 : spinup_time/*ms*/,pk);
            }
            else {
                loading_mode = LOAD_READY;
                PIC_RemoveSpecificEvents(IDE_ATAPI_SpinDown,pk);
                PIC_AddEvent(IDE_ATAPI_SpinDown,spindown_timeout/*ms*/,pk);
            }
        }
        power_state = 1;
    }
    else {
        LOG(LOG_MISC,LOG_DEBUG)("ATAPI CD-ROM drive is being asked to STOP the media");
        if (cdrom) cdrom->StopAudio();
        if (loading_mode == LOAD_READY || loading_mode == LOAD_DISC_READIED) {
            loading_mode = LOAD_IDLE;
            rb_valid = false;
            PIC_RemoveSpecificEvents(IDE_ATAPI_SpinDown,pk);
        }
    }

    atapi_done();
}

/* PREVENT ALLOW MEDIUM REMOVAL: lock or unlock the tray */
void IDEATAPICDROMDevice::prevent_allow() {
    const uint8_t PREVENT = atapi_cmd[4] & 3;

    locked = (PREVENT & 1) != 0;
    LOG(LOG_MISC,LOG_DEBUG)("ATAPI CD-ROM PREVENT/ALLOW MEDIA REMOVAL: prevent=%u locked=%u",PREVENT,locked);
    atapi_done();
}

/* GET EVENT STATUS NOTIFICATION (polled): operational change, power management and media events */
void IDEATAPICDROMDevice::get_event_status_notification() {
    const unsigned int AllocationLength = ((unsigned int)atapi_cmd[7] << 8u) + atapi_cmd[8];
    const uint8_t request = atapi_cmd[4];
    const uint8_t supported = 0x16; /* operational change, power management, media */
    unsigned int len = 4;

    if (!(atapi_cmd[1] & 1)) {
        /* asynchronous notification is not supported */
        set_sense(0x05,0x24);
        atapi_fail();
        return;
    }

    memset(sector,0,16);
    sector[3] = supported;

    CDROM_Interface *cdrom = getMSCDEXDrive();
    const bool present = !tray_open && cdrom != NULL && cdrom->class_id != CDROM_Interface::INTERFACE_TYPE::ID_FAKE &&
        loading_mode != LOAD_NO_DISC && loading_mode != LOAD_INSERT_CD;

    /* the class with a pending event first, otherwise "no change" of the first class asked for */
    uint8_t cls = 0;
    if ((request & 0x04) && power_event != 0) cls = 2;
    else if ((request & 0x10) && media_event != 0) cls = 4;
    else if (request & 0x02) cls = 1;
    else if (request & 0x04) cls = 2;
    else if (request & 0x10) cls = 4;

    if (cls == 0) {
        sector[2] = 0x80; /* NEA: no event available */
    }
    else {
        sector[2] = cls;
        len = 8;
        if (cls == 1) {
            /* operational change: none */
        }
        else if (cls == 2) {
            sector[4] = power_event;
            sector[5] = power_state;
            power_event = 0;
        }
        else if (cls == 4) {
            sector[4] = media_event;
            sector[5] = (uint8_t)((present ? 0x02 : 0x00) | (tray_open ? 0x01 : 0x00));
            media_event = 0;
        }
    }

    sector[0] = 0;
    sector[1] = (uint8_t)(len - 2u);
    atapi_data_in(MIN(len,AllocationLength));
}

/* GET CONFIGURATION: a CD-ROM (profile 0008h) in a drive that also reads DVD-ROMs (0010h) */
void IDEATAPICDROMDevice::get_configuration() {
    const unsigned int AllocationLength = ((unsigned int)atapi_cmd[7] << 8u) + atapi_cmd[8];
    const unsigned int RT = atapi_cmd[1] & 3u;
    const unsigned int start = ((unsigned int)atapi_cmd[2] << 8u) + atapi_cmd[3];
    CDROM_Interface *cdrom = getMSCDEXDrive();
    const bool present = !tray_open && cdrom != NULL && cdrom->class_id != CDROM_Interface::INTERFACE_TYPE::ID_FAKE;
    unsigned char *w = sector + 8;

    memset(sector,0,256);

    auto feature_desc = [&](unsigned int code,unsigned int version,bool persistent,bool current,const unsigned char *data,unsigned int len) {
        if (RT == 2 && code != start) return;
        if (code < start) return;
        if (RT == 1 && !current) return;
        w[0] = (unsigned char)(code >> 8u);
        w[1] = (unsigned char)code;
        w[2] = (unsigned char)((version << 2u) | (persistent ? 2u : 0u) | (current ? 1u : 0u));
        w[3] = (unsigned char)len;
        memcpy(w + 4,data,len);
        w += 4u + len;
    };

    const bool dvd = ata_level() >= 4; /* as mode page 2Ah: it could read a DVD, but the disc counts as a CD */
    const unsigned char profiles[8] = { 0x00, 0x10, 0x00, 0x00, 0x00, 0x08, (unsigned char)(present ? 0x01 : 0x00), 0x00 };
    const unsigned char core[4] = { 0x00, 0x00, 0x00, 0x02 };              /* ATAPI */
    const unsigned char morphing[4] = { 0x00, 0x00, 0x00, 0x00 };
    const unsigned char removable[4] = { 0x29, 0x00, 0x00, 0x00 };         /* tray, eject, lock */
    const unsigned char random_read[8] = { 0x00, 0x00, 0x08, 0x00, 0x00, 0x01, 0x00, 0x00 }; /* 2048 bytes/block */
    const unsigned char cd_read[4] = { 0x02, 0x00, 0x00, 0x00 };           /* C2 error pointers */
    const unsigned char cd_audio[4] = { 0x03, 0x00, 0x01, 0x00 };          /* separate volume and mute, 256 levels */

    feature_desc(0x0000,0,true,true,dvd ? profiles : profiles + 4,dvd ? 8 : 4);
    feature_desc(0x0001,0,true,true,core,4);
    feature_desc(0x0002,0,true,true,morphing,4);
    feature_desc(0x0003,0,true,true,removable,4);
    feature_desc(0x0010,0,false,present,random_read,8);
    feature_desc(0x001E,0,false,present,cd_read,4);
    if (dvd) feature_desc(0x001F,0,false,false,NULL,0); /* DVD read */
    feature_desc(0x0100,0,true,true,NULL,0);
    feature_desc(0x0103,0,false,present,cd_audio,4);
    {
        /* Real Time Streaming: SET CD SPEED, mode page 2Ah speeds; GET PERFORMANCE and SET STREAMING */
        const unsigned char rts[4] = { 0x0C, 0x00, 0x00, 0x00 };
        feature_desc(0x0107,3,false,present,rts,4);
    }

    const unsigned int len = (unsigned int)(w - sector);
    sector[0] = (unsigned char)((len - 4u) >> 24u);
    sector[1] = (unsigned char)((len - 4u) >> 16u);
    sector[2] = (unsigned char)((len - 4u) >> 8u);
    sector[3] = (unsigned char)(len - 4u);
    sector[6] = 0x00;
    sector[7] = present ? 0x08 : 0x00; /* current profile */
    atapi_data_in(MIN(len,AllocationLength));
}

/* READ DISC INFORMATION: a complete (finalized) disc */
void IDEATAPICDROMDevice::read_disc_information() {
    const unsigned int AllocationLength = ((unsigned int)atapi_cmd[7] << 8u) + atapi_cmd[8];
    CDROM_Interface *cdrom = getMSCDEXDrive();
    int first = 1,last = 1,sessions = 1,sfirst = 1,slast = 1;
    TMSF leadOut,slead;
    unsigned char dtype = 0;

    memset(sector,0,34);
    if (cdrom != NULL && cdrom->GetAudioTracks(first,last,leadOut)) {
        sessions = cdrom->GetSessionCount();
        if (!cdrom->GetSessionInfo(sessions,sfirst,slast,slead,dtype)) {
            sfirst = first;
            slast = last;
        }
    }

    sector[1] = 32;
    sector[2] = 0x0E;                       /* last session complete, disc complete */
    sector[3] = (unsigned char)first;
    sector[4] = (unsigned char)sessions;
    sector[5] = (unsigned char)sfirst;
    sector[6] = (unsigned char)slast;
    sector[7] = 0x20;                       /* unrestricted use */
    sector[8] = dtype;                      /* CD-DA/CD-ROM or CD-ROM XA */
    memset(sector + 16,0xFF,8);             /* no next session lead-in / last possible lead-out */
    atapi_data_in(MIN(34u,AllocationLength));
}

/* READ TRACK INFORMATION: address type 0 = LBA, 1 = track, 2 = session */
void IDEATAPICDROMDevice::read_track_information() {
    const unsigned int AllocationLength = ((unsigned int)atapi_cmd[7] << 8u) + atapi_cmd[8];
    const unsigned int type = atapi_cmd[1] & 3u;
    const uint32_t value = ((uint32_t)atapi_cmd[2] << 24u) | ((uint32_t)atapi_cmd[3] << 16u) | ((uint32_t)atapi_cmd[4] << 8u) | atapi_cmd[5];
    CDROM_Interface *cdrom = getMSCDEXDrive();
    int first,last,track = -1;
    TMSF leadOut;

    if (cdrom == NULL || !cdrom->GetAudioTracks(first,last,leadOut)) {
        set_sense(0x02,0x3A,0x01);
        return;
    }

    auto track_start = [&](int t) -> Bitu {
        TMSF s;
        unsigned char a;
        if (t > last) return atapi_capacity(cdrom);
        if (!cdrom->GetAudioTrackInfo(t,s,a)) return 0;
        const Bitu f = ((Bitu)s.min * 60u + s.sec) * 75u + s.fr;
        return f >= 150u ? f - 150u : 0u;
    };

    if (type == 0) {
        for (int t=first;t <= last;t++) if (value >= track_start(t)) track = t;
    }
    else if (type == 1) {
        if ((int)value >= first && (int)value <= last) track = (int)value;
    }
    else if (type == 2) {
        int sf,sl;
        TMSF sld;
        unsigned char dt;
        if (cdrom->GetSessionInfo((int)value,sf,sl,sld,dt)) track = sf;
    }

    if (track < 0) {
        set_sense(0x05,0x24);
        return;
    }

    TMSF s;
    unsigned char attr = 0;
    cdrom->GetAudioTrackInfo(track,s,attr);
    const Bitu tstart = track_start(track);
    const Bitu tsize = track_start(track + 1) - tstart;
    const int mode = cdrom->GetSectorMode((unsigned long)tstart);

    memset(sector,0,36);
    sector[1] = 34;
    sector[2] = (unsigned char)track;
    sector[3] = 1;                                      /* session */
    sector[5] = (unsigned char)(attr >> 4u);            /* track mode (control) */
    sector[6] = (unsigned char)(mode == 1 ? 0x01 : (mode == 2 ? 0x02 : 0x0F)); /* data mode */
    host_writed(sector + 8,0); sector[8] = (unsigned char)(tstart >> 24u); sector[9] = (unsigned char)(tstart >> 16u);
    sector[10] = (unsigned char)(tstart >> 8u); sector[11] = (unsigned char)tstart;
    sector[24] = (unsigned char)(tsize >> 24u); sector[25] = (unsigned char)(tsize >> 16u);
    sector[26] = (unsigned char)(tsize >> 8u); sector[27] = (unsigned char)tsize;
    prepare_read(0,MIN(36u,AllocationLength));
}

/* SET CD SPEED: read speed in kB/s (FFFFh = as fast as possible), up to the drive's maximum */
void IDEATAPICDROMDevice::set_cd_speed() {
    const unsigned int kbps = ((unsigned int)atapi_cmd[2] << 8u) + atapi_cmd[3];
    unsigned int x = kbps == 0xFFFFu ? max_speed : (kbps + 88u) / 176u;

    if (x < 1) x = 1;
    if (x > max_speed) x = max_speed;
    cur_speed = x;
    LOG(LOG_MISC,LOG_DEBUG)("ATAPI CD-ROM: read speed set to %ux",cur_speed);
    atapi_done();
}

IDEATAPICDROMDevice::IDEATAPICDROMDevice(IDEController *c,unsigned char drive_index,bool _slave,CDROM_Interface *n_cdrom) : IDEDevice(c,_slave) {
    this->drive_index = drive_index;
    sector_i = sector_total = 0;
    atapi_to_host = false;
    host_maximum_byte_count = 0;
    LBA = 0;
    LBAnext = 0;
    TransferLength = 0;
    TransferLengthRemaining = 0;
    memset(atapi_cmd, 0, sizeof(atapi_cmd));
    atapi_cmd_i = 0;
    atapi_cmd_total = 0;
    memset(sector, 0, sizeof(sector));

    if (n_cdrom) (cdrom = n_cdrom)->Addref();
    cd_buffer.assign(65536,0);

    memset(sense,0,sizeof(sense));
    IDEATAPICDROMDevice::set_sense(/*SK=*/0);

    cd_insertion_time = 4000; /* a quick user that can switch CDs in 4 seconds */
    if (c->cd_insertion_time > 0) cd_insertion_time = c->cd_insertion_time;

    spinup_time = 1000; /* drive takes 1 second to spin up from idle */
    if (c->spinup_time > 0) spinup_time = c->spinup_time;

    spindown_timeout = 10000; /* drive spins down automatically after 10 seconds */
    if (c->spindown_timeout > 0) spindown_timeout = c->spindown_timeout;

    loading_mode = LOAD_IDLE;
    has_changed = false;
    mech_init();

    type = IDE_TYPE_CDROM;
    id_serial = drive_serial("123456789",c->interface_index,_slave,1/*secondary master*/);
    id_firmware_rev = "0.84-X";
    id_model = "DOSBox-X ATAPI CD-ROM";

    /* INQUIRY strings */
    if (c->scsi != NULL) {
        id_mmc_vendor_id = "DOSBox-X";
        id_mmc_product_id = "SCSI CD-ROM";
        id_mmc_product_rev = "1.0";
    }
    else if (IS_PC98_ARCH) {
        /* The OAK IDE CD-ROM driver that most PC-98 HDI game images use?
         * It will NOT talk to this emulation unless we report ourself as an NEC CD-ROM drive.
         * Yes, really. It will issue an INQUIRY and then do a REP CMPSW on the first 20 bytes
         * to make sure it says "NEC CD-ROM DRIVE". */
        id_mmc_vendor_id = "NEC";
        id_mmc_product_id = "CD-ROM DRIVE";
        id_mmc_product_rev = "FAKE";
        /* Second thing: That particular driver seems to assume the CD-ROM drive only transfers
         * one CD-ROM sector per DRQ (like many CD-ROM drives in the 1990s did because they had
         * small transfer buffers).
         *
         * We HAVE to emulate this behavior or else the PC-98 driver will stall and error out
         * if any attempt is made to read more than one sector at a time! */
        sector_transfer_limit = 1;
    }
    else {
        id_mmc_vendor_id = "DOSBox-X";
        id_mmc_product_id = "ATAPI CD-ROM";
        id_mmc_product_rev = "0.84-X";
    }
}

IDEATAPICDROMDevice::~IDEATAPICDROMDevice() {
    for (auto &cd : cdrom_swaplist) {
        cd->Release();
        cd = NULL;
    }
    cdrom_swaplist.clear();
    cdrom_swaplist_pos = 0;
    if (cdrom) {
        cdrom->Release();
        cdrom = NULL;
    }
}

void IDEATAPICDROMDevice::host_reset_complete() {
    IDEDevice::host_reset_complete();
    if (power_state == 4) power_state = 3; /* a reset wakes the drive from sleep */
    rmsn_enabled = rmsn_mc = rmsn_mcr = false; /* resets disable Media Status Notification */
    read_retries = IDE_CD_READ_RETRIES;
    no_ecc = false;
    dma_cmd = false;
}

void IDEATAPICDROMDevice::set_signature() {
    count = 0x01;
    lba[0] = 0x01;
    lba[1] = 0x14;  /* <- magic ATAPI identification */
    lba[2] = 0xEB;
    drivehead &= 0x10;
}

void IDEATAPICDROMDevice::on_mode_select_io_complete() {
    const bool ten = (atapi_cmd[0] == 0x55);
    unsigned int AllocationLength = ten ? (((unsigned int)atapi_cmd[7] << 8) + atapi_cmd[8]) : atapi_cmd[4];
    unsigned char *scan,*fence;

    /* the mode parameter header (8 bytes for MODE SELECT(10), 4 bytes for (6)) is followed by
     * the block descriptors and the mode pages. Windows 95 seems to send all zeros in the
     * header, so ignore it. Only the read error recovery page can be changed (see mode_sense()),
     * the others are only logged. */

    scan = sector + (ten ? 8 : 4);
    if (controller->scsi != NULL) scan += ten ? (((unsigned int)sector[6] << 8u) + sector[7]) : sector[3]; /* block descriptors */
    fence = sector + MIN((unsigned int)sector_total,(unsigned int)AllocationLength);

    while ((scan+2) < fence) {
        unsigned char PAGE = *scan++;
        unsigned int LEN = (unsigned int)(*scan++);

        if ((scan+LEN) > fence) {
            LOG(LOG_MISC,LOG_DEBUG)("ATAPI MODE SELECT warning, page_0 length extends %u bytes past buffer",(unsigned int)(scan+LEN-fence));
            break;
        }

        LOG(LOG_MISC,LOG_DEBUG)("ATAPI MODE SELECT, PAGE 0x%02x len=%u",PAGE,LEN);
        if ((PAGE & 0x3F) == 0x01 && LEN >= 2) {
            no_ecc = (scan[0] & 0x01) != 0;
            read_retries = scan[1];
            LOG(LOG_MISC,LOG_DEBUG)("ATAPI: read error recovery 0x%02x, %u retries",scan[0],scan[1]);
        }
        scan += LEN;
    }
}

void IDEATAPICDROMDevice::atapi_io_completion() {
    /* for most ATAPI PACKET commands, the transfer is done and we need to clear
       all indication of a possible data transfer */

    if (count != 0x03) { /* the command was expecting data. now it can act on it */
        switch (atapi_cmd[0]) {
            case 0x28:/*READ(10)*/
            case 0xA8:/*READ(12)*/
            case 0xBE:/*READ CD*/
            case 0xB9:/*READ CD MSF*/
                /* more sectors to transfer: the next DRQ data block, when the sectors have been read */
                if (TransferLengthRemaining != 0) {
                    LBA = LBAnext;
                    TransferLength = TransferLengthRemaining;
                    if (TransferLength > sector_transfer_limit)
                        TransferLength = sector_transfer_limit;
                    {
                        const Bitu per = (atapi_cmd[0] == 0x28 || atapi_cmd[0] == 0xA8) ? 2048u : IDE_CD_MAX_READCD_SECTOR;
                        Bitu fit = (dma_cmd ? (Bitu)sizeof(sector) : MIN((Bitu)sizeof(sector),(Bitu)host_maximum_byte_count)) / per;
                        if (fit == 0) fit = 1;
                        if (TransferLength > fit) TransferLength = fit;
                    }
                    TransferLength = readable_sectors(LBA,TransferLength);
                    TransferLengthRemaining -= TransferLength;

                    count = 0x02;
                    state = IDE_DEV_ATAPI_BUSY;
                    status = IDE_STATUS_BUSY;
                    schedule(cd_access(LBA,TransferLength,PIC_FullIndex()));
                    return;
                }
                break;

            case 0x15: /* MODE SELECT(6) */
            case 0x55: /* MODE SELECT(10) */
                on_mode_select_io_complete();
                break;
            case 0x3B: /* WRITE BUFFER */
                write_buffer_done();
                return;
            case 0xB6: /* SET STREAMING */
                set_streaming_done();
                return;
        }
    }

    count = 0x03; /* no more data (command/data=1, input/output=1) */
    status = IDE_STATUS_DRIVE_READY|IDE_STATUS_DRIVE_SEEK_COMPLETE;
    state = IDE_DEV_READY;
    allow_writing = true;

    /* Apparently: real IDE ATAPI controllers fire another IRQ after the transfer.
       And there are MS-DOS CD-ROM drivers that assume that. */
    raise_irq();
}
    
void IDEATAPICDROMDevice::io_completion() {
    /* lower DRQ */
    status &= ~IDE_STATUS_DRQ;

    /* depending on the command, either continue it or finish up */
    switch (command) {
        case 0xA0:/*ATAPI PACKET*/
            atapi_io_completion();
            break;
        default: /* most commands: signal drive ready, return to ready state */
            /* NTS: Some MS-DOS CD-ROM drivers will loop endlessly if we never set "drive seek complete"
                    because they like to hit the device with DEVICE RESET (08h) whether or not it's
                a hard disk or CD-ROM drive */
            status = IDE_STATUS_DRIVE_READY|IDE_STATUS_DRIVE_SEEK_COMPLETE;
            state = IDE_DEV_READY;
            allow_writing = true;
            count = 0x03; /* no more data (command/data=1, input/output=1) */
	    break;
    }
}

/* ------------------------------------------------------------------------------------------
 * ATA hard disk: drive mechanics
 *
 * The disk turns at "hard disk rpm". The media data rate is the "hard drive data rate limit"
 * setting, which decides how many sectors pass under the head per revolution. Seeks take from
 * about 1.5ms (next cylinder) to about 18ms (full stroke), then the drive waits for the sector to
 * come around. After a read the drive goes on reading ahead into its buffer, so that sequential
 * reads do not have to wait a revolution. Writes go to the write cache (unless disabled with SET
 * FEATURES) and are written behind, the next access waits for that. A disk that is spun down
 * (STANDBY, SLEEP, or the standby timer) spins up again on the next access.
 * ------------------------------------------------------------------------------------------ */

extern int disk_data_rate;

#define IDE_HD_READAHEAD_SECTORS        256u    /* read-ahead buffer */
#define IDE_HD_WRITE_CACHE_SECTORS      512u    /* write cache */
#define IDE_HD_TRACK_TO_TRACK_MS        1.5
#define IDE_HD_FULL_STROKE_MS           18.0
#define IDE_HD_COMMAND_MS               0.05    /* command overhead */

static void IDE_ATA_StandbyTimer(Bitu pk);

void IDEATADevice::mech_init() {
    instant = controller->hd_instant;
    rpm = controller->hd_rpm > 0 ? (double)controller->hd_rpm : 5400.0;
    spinup_ms = controller->hd_spinup_time > 0 ? (double)controller->hd_spinup_time : 4000.0;
    rev_ms = 60000.0 / rpm;

    if (disk_data_rate > 0) {
        double spt = rev_ms / (512.0 * 1000.0 / (double)disk_data_rate);
        if (spt < 17) spt = 17;
        if (spt > 2000) spt = 2000;
        media_spt = (unsigned int)spt;
        sector_ms = rev_ms / media_spt;
    }
    else {
        /* no data rate limit: the data comes off the disk as fast as it is asked for */
        media_spt = sects != 0 ? (unsigned int)sects : 63u;
        sector_ms = 0;
    }

    media_heads = 4;
    media_cyls = (factory_LBA ? factory_LBA : LBA) / ((uint64_t)media_spt * media_heads) + 1u;
    spinning = true;
    spin_origin = 0;
    spin_ready_at = 0;
    power = PWR_ACTIVE;
    ra_valid = false;
    mech_free_at = 0;
    wb_next = ~((uint64_t)0u);
    head_cyl = 0;
}

/* spin up the disk if it is stopped, returns when it is up to speed */
double IDEATADevice::spin_up(double t) {
    if (instant) {
        spinning = true;
        if (power != PWR_IDLE) power = PWR_ACTIVE;
        return t;
    }

    if (!spinning) {
        LOG(LOG_MISC,LOG_DEBUG)("IDE ATA: spinning up");
        spinning = true;
        spin_ready_at = t + spinup_ms;
        spin_origin = spin_ready_at;
        spinup_count++;
        wrv_done = 0;           /* Write-Read-Verify counts the sectors written after spin-up */
    }
    if (power != PWR_IDLE) power = PWR_ACTIVE;
    if (t < spin_ready_at) t = spin_ready_at;
    return t;
}

/* time to move the heads from the cylinder they are on to another */
double IDEATADevice::seek_ms(uint64_t to_cyl) const {
    const uint64_t d = to_cyl > head_cyl ? to_cyl - head_cyl : head_cyl - to_cyl;
    if (d == 0) return 0;
    /* Automatic Acoustic Management: quiet seeks are slower */
    return seek_scale() * (IDE_HD_TRACK_TO_TRACK_MS + (IDE_HD_FULL_STROKE_MS - IDE_HD_TRACK_TO_TRACK_MS) * sqrt((double)(d - 1u) / (double)media_cyls));
}

void IDEATADevice::spin_down(double t,bool sleep) {
    (void)t;
    if (spinning) LOG(LOG_MISC,LOG_DEBUG)("IDE ATA: spinning down%s",sleep ? " (sleep)" : "");
    spinning = false;
    ra_valid = false;
    wb_next = ~((uint64_t)0u);
    power = sleep ? PWR_SLEEP : PWR_STANDBY;
}

/* standby timer: the disk spins down after this long without access */
void IDEATADevice::set_standby_timer(uint8_t v) {
    if (v == 0) standby_timer_ms = 0;
    else if (v <= 240) standby_timer_ms = v * 5000.0;
    else if (v <= 251) standby_timer_ms = (v - 240) * 30.0 * 60000.0;
    else if (v == 252) standby_timer_ms = 21.0 * 60000.0;
    else if (v == 253) standby_timer_ms = 8.0 * 3600000.0;
    else if (v == 255) standby_timer_ms = 21.0 * 60000.0 + 15000.0;
    else standby_timer_ms = 0;
    note_activity(PIC_FullIndex());
}

void IDEATADevice::note_activity(double t) {
    const unsigned int pk = IDEEventPack(controller->interface_index,slave?1u:0u).get();

    if (t > last_activity) last_activity = t;
    PIC_RemoveSpecificEvents(IDE_ATA_StandbyTimer,pk);

    /* the disk spins down after the shortest of: the standby timer, the advanced power management level,
     * the NV Cache power mode (minimum high-power time) */
    double timeout = standby_timer_ms;
    const double apm = apm_standby_ms();
    if (apm > 0 && (timeout <= 0 || apm < timeout)) timeout = apm;
    if (nvc_pm && f_nvpm()) {
        const double nv = nvc_min_high_s > 0 ? nvc_min_high_s * 1000.0 : 1000.0;
        if (timeout <= 0 || nv < timeout) timeout = nv;
    }
    if (timeout > 0 && spinning) {
        double d = last_activity + timeout - PIC_FullIndex();
        if (d < 1) d = 1;
        PIC_AddEvent(IDE_ATA_StandbyTimer,d,pk);
    }
}

/* time at which n sectors from addr have been read off (or written to) the disk, the access
 * starting at time t. Updates the head position and the read-ahead buffer. */
double IDEATADevice::media_access(uint64_t addr,unsigned int n,bool write,double t) {
    if (instant || faked_command) {
        /* no delays, but an access still spins the disk up (unless the NV Cache has the sectors) */
        if (nvc_covers(addr,n)) return t;
        if (!spinning) {
            spinning = true;
            spin_ready_at = t;
            spinup_count++;
        }
        if (power != PWR_IDLE) power = PWR_ACTIVE;
        heads_unloaded = false;
        return t;
    }

    /* NV Cache: pinned sectors are read and written in flash memory, without the disk */
    if (nvc_covers(addr,n)) {
        note_activity(t);
        return t + (double)n * (write ? 0.017 : 0.010);
    }
    if (nvc_pm && f_nvpm() && !spinning) {
        /* a miss in NV Cache power mode: QUERY NV CACHE MISSES reports it */
        if (!nvc_misses.empty() && nvc_misses.back().first + nvc_misses.back().second == addr && nvc_misses.back().second + n <= 0xFFFFu)
            nvc_misses.back().second = (uint16_t)(nvc_misses.back().second + n);
        else if (nvc_misses.size() < 64)
            nvc_misses.push_back(std::make_pair(addr,(uint16_t)(n > 0xFFFFu ? 0xFFFFu : n)));
    }

    t = spin_up(t);
    if (heads_unloaded) {
        /* the heads come back off the ramp */
        t += 20.0;
        heads_unloaded = false;
    }

    /* sectors in the read-ahead buffer, or being read into it now */
    if (!write && ra_valid && addr >= ra_first && addr + n <= ra_limit) {
        double avail = ra_time + ((double)(addr + n) - (double)ra_next) * sector_ms;
        if (avail < t) avail = t;
        /* the drive keeps reading ahead as the buffer is emptied */
        if (addr + n + IDE_HD_READAHEAD_SECTORS > ra_limit) ra_limit = addr + n + IDE_HD_READAHEAD_SECTORS;
        note_activity(avail);
        return avail;
    }

    /* a write that continues the one the mechanism is still writing from the cache is written
     * right after it, on the same revolution (Windows 9x writes files one sector at a time) */
    const bool streaming = write && addr == wb_next && t <= mech_free_at;

    /* the mechanism finishes writing what is in the write cache first */
    if (t < mech_free_at) t = mech_free_at;

    if (!streaming) {
        t += seek_ms((addr / media_spt) / media_heads);

        /* wait for the sector to come around. The sector right after the head comes around at
         * once: without the tolerance, rounding made that a wait of a whole revolution */
        double a = fmod((t - spin_origin) / rev_ms,1.0);
        if (a < 0) a += 1.0;
        double w = (double)(addr % media_spt) / media_spt - a;
        if (w < 0 && w > -1e-9) w = 0;
        if (w < 0) w += 1.0;
        t += w * rev_ms;
    }
    wb_next = write ? addr + n : ~((uint64_t)0u);

    /* the sectors pass under the head */
    t += n * sector_ms;
    head_cyl = ((addr + n - 1u) / media_spt) / media_heads;

    if (!write && read_lookahead) {
        ra_valid = true;
        ra_first = addr;
        ra_next = addr + n;
        ra_time = t;
        ra_limit = addr + n + IDE_HD_READAHEAD_SECTORS;
    }
    else {
        ra_valid = false;
    }

    note_activity(t);
    return t;
}

/* A BIOS disk call (INT 13h, PC-98 INT 1Bh) carried out with ATA commands: returns the time at which
 * the BIOS would return. Reads return when the last sector has come off the disk (or out of the read-ahead
 * buffer), writes when the data is in the write cache (or on the disk, without it). */
double IDEATADevice::bios_access(uint64_t addr,unsigned int n,IDEBiosDiskOp op,double now) {
    const double t = now + (instant ? 0 : IDE_HD_COMMAND_MS);

    if (n == 0) n = 1;
    if (LBA != 0 && addr >= LBA) addr = LBA - 1u; /* the drive still seeks before it reports IDNF */
    if (addr + n > LBA && LBA != 0) n = (unsigned int)(LBA - addr);

    switch (op) {
        case IDEBiosDiskOp::Read:
        case IDEBiosDiskOp::Verify:
            return media_access(addr,n,false,t);
        case IDEBiosDiskOp::Write: {
            const double written = media_access(addr,n,true,t);
            if (!write_cache || instant) return written;

            /* write behind: the mechanism is busy writing the cache until "written" */
            mech_free_at = written;
            const double done = written - IDE_HD_WRITE_CACHE_SECTORS * sector_ms;
            return done > t ? done : t;
        }
        case IDEBiosDiskOp::Seek:
        case IDEBiosDiskOp::Recalibrate: {
            const uint64_t cyl = op == IDEBiosDiskOp::Seek ? (addr / media_spt) / media_heads : 0u;
            double r = spin_up(t);
            if (!instant) {
                if (r < mech_free_at) r = mech_free_at;
                r += seek_ms(cyl);
            }
            head_cyl = cyl;
            wb_next = ~((uint64_t)0u);
            if (op == IDEBiosDiskOp::Recalibrate) ra_valid = false;
            note_activity(r);
            return r;
        }
    }

    return t;
}

void IDEATADevice::schedule(double at_ms) {
    const unsigned int pk = IDEEventPack(controller->interface_index,slave?1u:0u).get();
    double d = at_ms - PIC_FullIndex();

    if (faked_command) d = 0.000001;
    else if (d < 0.00001) d = 0.00001;

    PIC_RemoveSpecificEvents(IDE_DelayedCommand,pk);
    PIC_AddEvent(IDE_DelayedCommand,d,pk);
}

static void IDE_ATA_StandbyTimer(Bitu pk) {
    IDEEventPack ep(pk);
    IDEController *ctrl = GetIDEController(ep.interface());
    if (ctrl == NULL) return;

    IDEDevice *dev = ctrl->device[ep.device()];
    if (dev == NULL || dev->type != IDE_TYPE_HDD) return;

    IDEATADevice *ata = (IDEATADevice*)dev;
    if (ata->state != IDE_DEV_READY || !ata->spinning) return;
    /* the drive does not change power states by itself during a self-test or off-line data collection */
    ata->selftest_update(PIC_FullIndex());
    if (ata->selftest_running || ata->smart_offline_status == 0x03) {
        ata->note_activity(PIC_FullIndex());
        return;
    }
    LOG(LOG_MISC,LOG_DEBUG)("IDE ATA: standby timer expired");
    ata->spin_down(PIC_FullIndex(),false);
}

/* ------------------------------------------------------------------------------------------
 * ATA hard disk: command execution
 * ------------------------------------------------------------------------------------------ */

bool IDEATADevice::command_is_ext() {
    return (sector_cmd_flags(command) & ATAC_EXT) != 0;
}

bool IDEATADevice::command_is_multiple() {
    return (sector_cmd_flags(command) & ATAC_MULT) != 0;
}

bool IDEATADevice::command_is_write() {
    return (sector_cmd_flags(command) & ATAC_WRITE) != 0;
}

/* take the address and sector count of the command from the registers */
bool IDEATADevice::decode_address(bool ext,bool check) {
    /* TCQ commands have the sector count in the Feature register (the Count register holds the tag) */
    const uint16_t cnt_lo = cmd_count_in_feature ? feature : count;
    const uint8_t cnt_hi = cmd_count_in_feature ? hob_feature : hob_count;

    cmd_ext = ext;

    if (ext) {
        /* LBA48: the previous register contents are the high order bytes */
        if (!int13_enable_48bitLBA || !(drivehead & 0x40)) return false;
        cmd_lba = true;
        cur_lba = ((uint64_t)(lba[0] & 0xFFu)) | ((uint64_t)(lba[1] & 0xFFu) << 8u) | ((uint64_t)(lba[2] & 0xFFu) << 16u) |
            ((uint64_t)hob_lba[0] << 24u) | ((uint64_t)hob_lba[1] << 32u) | ((uint64_t)hob_lba[2] << 40u);
        cur_count = ((uint32_t)cnt_hi << 8u) | (cnt_lo & 0xFFu);
        if (cur_count == 0) cur_count = 65536;
    }
    else {
        cur_count = cnt_lo & 0xFFu;
        if (cur_count == 0) cur_count = 256;

        if (drivehead & 0x40) {
            cmd_lba = true;
            cur_lba = ((uint64_t)(drivehead & 0xFu) << 24u) | (lba[0] & 0xFFu) |
                ((uint64_t)(lba[1] & 0xFFu) << 8u) | ((uint64_t)(lba[2] & 0xFFu) << 16u);
        }
        else {
            const unsigned int s = lba[0] & 0xFFu,h = drivehead & 0xFu,c = ide_chs_cylinder(lba);

            cmd_lba = false;
            if (s == 0 || s > sects || h >= heads || c >= cyls) {
                LOG(LOG_MISC,LOG_DEBUG)("IDE ATA: C/H/S %u/%u/%u out of bounds %u/%u/%u",
                    c,h,s,(unsigned int)cyls,(unsigned int)heads,(unsigned int)sects);
                return false;
            }
            cur_lba = ((uint64_t)c * heads + h) * sects + (s - 1u);
        }
    }

    if (check && cur_lba >= LBA) return false;
    return true;
}

/* the address registers show this sector, in the addressing mode of the command */
void IDEATADevice::update_address_registers(uint64_t addr) {
    if (cmd_ext) {
        lba[0] = addr & 0xFFu;
        lba[1] = (addr >> 8u) & 0xFFu;
        lba[2] = (addr >> 16u) & 0xFFu;
        hob_lba[0] = (uint8_t)(addr >> 24u);
        hob_lba[1] = (uint8_t)(addr >> 32u);
        hob_lba[2] = (uint8_t)(addr >> 40u);
    }
    else if (cmd_lba) {
        lba[0] = addr & 0xFFu;
        lba[1] = (addr >> 8u) & 0xFFu;
        lba[2] = (addr >> 16u) & 0xFFu;
        drivehead = (uint8_t)((drivehead & 0xF0u) | ((addr >> 24u) & 0xFu));
    }
    else if (sects != 0 && heads != 0) {
        const uint64_t c = addr / (sects * heads);
        lba[0] = (uint16_t)((addr % sects) + 1u);
        lba[1] = c & 0xFFu;
        lba[2] = (c >> 8u) & 0xFFu;
        drivehead = (uint8_t)((drivehead & 0xF0u) | ((addr / sects) % heads));
    }
}

/* sectors in the next DRQ data block */
unsigned int IDEATADevice::block_count() {
    const unsigned int fl = sector_cmd_flags(command);
    uint64_t n = 1;

    if (fl & ATAC_MULT) n = multiple_sector_count;
    if (fl & (ATAC_VERIFY|ATAC_DMA)) n = sizeof(sector) / 512u;  /* no DRQ blocks: verify, DMA */
    if (fl & ATAC_LONG) n = 1;
    if (n > cur_count) n = cur_count;
    if (n > sizeof(sector) / 512u) n = sizeof(sector) / 512u;
    if (n == 0) n = 1;
    return (unsigned int)n;
}

/* the command ends with an error at sector cur_lba: the registers show where and how many sectors are left */
void IDEATADevice::sector_error(uint8_t err) {
    update_address_registers(cur_lba);
    count = cur_count & 0xFFu;
    if (cmd_ext) hob_count = (uint8_t)(cur_count >> 8u);
    LOG(LOG_MISC,LOG_DEBUG)("IDE ATA: command %02x error %02x at sector %llu",command,err,(unsigned long long)cur_lba);
    abort_with_error(err);
}

/* read cur_block sectors from cur_lba into the sector buffer */
void IDEATADevice::read_block() {
    const unsigned int fl = sector_cmd_flags(command);
    imageDisk *disk = getBIOSdisk();
    if (disk == NULL) {
        sector_error(0x04/*ABRT*/);
        return;
    }
    if (stream_timeout()) return;

    for (unsigned int i=0;i < cur_block;i++) {
        if (cur_lba + i >= LBA) {
            cur_lba += i;
            cur_count -= i;
            sector_error(0x10/*IDNF*/);
            return;
        }
        if (disk->Read_AbsoluteSector((uint32_t)(cur_lba + i),sector + (i * 512u)) != Int13Status::NoError) {
            cur_lba += i;
            cur_count -= i;
            update_address_registers(cur_lba);
            log_error(0x40);
            sector_error(0x40/*UNC*/);
            return;
        }
        /* an uncorrectable sector (WRITE UNCORRECTABLE EXT, WRITE LONG with bad ECC). READ LONG does not check. */
        if (!(fl & ATAC_LONG) && !unc_sectors.empty()) {
            auto u = unc_sectors.find(cur_lba + i);
            if (u != unc_sectors.end()) {
                if ((fl & ATAC_STREAM) && stream_rc) {
                    /* Read Continuous: the data goes to the host anyway, the error is logged */
                    StreamErr e = { (uint16_t)((feature & 0xFFu) | ((unsigned int)hob_feature << 8u)),0x41,0x40,cur_lba + i,1 };
                    if (rd_stream_err.size() >= 31) rd_stream_err.erase(rd_stream_err.begin());
                    rd_stream_err.push_back(e);
                    if (rd_stream_err_count < 0xFFFF) rd_stream_err_count++;
                    stream_se = true;
                    continue;
                }
                cur_lba += i;
                cur_count -= i;
                update_address_registers(cur_lba);
                if (u->second & 1u) log_error(0x40);
                sector_error(0x40/*UNC*/);
                return;
            }
        }
    }

    if (fl & ATAC_VERIFY) {
        /* verify: no data transfer, the command is done when all sectors are verified */
        cur_lba += cur_block;
        cur_count -= cur_block;
        progress_count += cur_block;
        if (cur_count == 0) {
            update_address_registers(cur_lba - 1u);
            count = 0;
            if (cmd_ext) hob_count = 0;
            state = IDE_DEV_READY;
            status = IDE_STATUS_DRIVE_READY|IDE_STATUS_DRIVE_SEEK_COMPLETE;
            allow_writing = true;
            raise_irq();
        }
        else {
            cur_block = block_count();
            schedule(media_access(cur_lba,cur_block,false,PIC_FullIndex()));
        }
        return;
    }

    /* the data block is ready for the host */
    state = IDE_DEV_DATA_READ;
    status = IDE_STATUS_DRQ|IDE_STATUS_DRIVE_READY|IDE_STATUS_DRIVE_SEEK_COMPLETE;
    if (fl & ATAC_QUEUED) count = (uint16_t)((queue_tag << 3u) | 0x02u); /* I/O=1 C/D=0: data to the host */
    if (fl & ATAC_LONG) {
        /* the vendor specific bytes follow the data, one per word in bits 7:0 */
        uint8_t ecc[64];
        sector_ecc(sector,ecc);
        if (unc_sectors.count(cur_lba)) ecc[0] ^= 0xFF;
        for (unsigned int i=0;i < ecc_bytes;i++) {
            sector[512 + i*2u] = ecc[i];
            sector[513 + i*2u] = 0;
        }
        prepare_read(0,512u + 2u * ecc_bytes);
    }
    else {
        prepare_read(0,512u * cur_block);
    }
    data_phase_ready();
}

/* the host has written cur_block sectors into the sector buffer: write them to cur_lba */
void IDEATADevice::write_block() {
    const unsigned int fl = sector_cmd_flags(command);
    imageDisk *disk = getBIOSdisk();
    if (disk == NULL) {
        sector_error(0x04/*ABRT*/);
        return;
    }
    if (stream_timeout()) return;

    for (unsigned int i=0;i < cur_block;i++) {
        if (cur_lba + i >= LBA) {
            cur_lba += i;
            cur_count -= i;
            sector_error(0x10/*IDNF*/);
            return;
        }
        if (disk->Write_AbsoluteSector((uint32_t)(cur_lba + i),sector + (i * 512u)) != Int13Status::NoError) {
            cur_lba += i;
            cur_count -= i;
            update_address_registers(cur_lba);
            log_error(0x10);
            sector_error(0x10/*IDNF*/);
            return;
        }
    }
    sectors_written(cur_lba,cur_block);
    if (fl & ATAC_LONG) {
        /* WRITE LONG: the device does not make the ECC, if the host's does not match the sector is bad */
        uint8_t ecc[64];
        bool match = true;
        sector_ecc(sector,ecc);
        for (unsigned int i=0;i < ecc_bytes;i++) if (sector[512 + i*2u] != ecc[i]) match = false;
        if (!match) unc_sectors[cur_lba] = 1;
    }

    cur_lba += cur_block;
    cur_count -= cur_block;
    progress_count += cur_block;

    if (cur_count == 0) {
        update_address_registers(cur_lba - 1u);
        count = 0;
        if (cmd_ext) hob_count = 0;
        if (fl & ATAC_QUEUED) count = (uint16_t)((queue_tag << 3u) | 0x03u); /* I/O=1 C/D=1: command complete */
        state = IDE_DEV_READY;
        status = IDE_STATUS_DRIVE_READY|IDE_STATUS_DRIVE_SEEK_COMPLETE;
        allow_writing = true;
        raise_irq();
        return;
    }

    /* ready for the next data block */
    cur_block = block_count();
    state = IDE_DEV_DATA_WRITE;
    status = IDE_STATUS_DRQ|IDE_STATUS_DRIVE_READY|IDE_STATUS_DRIVE_SEEK_COMPLETE;
    prepare_write(0,512u * cur_block);
    data_phase_ready();
}

void IDEATADevice::io_completion() {
    /* lower DRQ */
    status &= ~IDE_STATUS_DRQ;

    /* the data of a command that is not a sector read or write */
    if (xk == XK_IN) {
        xbuf_pos += sector_total;
        if (xbuf_pos < xbuf.size()) {
            buf_load_block();
            data_phase_ready();
        }
        else {
            xk = XK_NONE;
            state = IDE_DEV_READY;
            status = IDE_STATUS_DRIVE_READY|IDE_STATUS_DRIVE_SEEK_COMPLETE;
            allow_writing = true;
            if (dma_cmd) raise_irq(); /* PIO data-in has no interrupt after the last block */
        }
        return;
    }
    if (xk == XK_OUT) {
        const size_t n = (std::min)((size_t)sector_total,xbuf.size() - xbuf_pos);
        memcpy(xbuf.data() + xbuf_pos,sector,n);
        xbuf_pos += n;
        if (xbuf_pos < xbuf.size()) {
            buf_load_block();
            data_phase_ready(); /* PIO: an interrupt for each further block */
        }
        else {
            state = IDE_DEV_BUSY;
            status = IDE_STATUS_BUSY;
            buf_out_done();
        }
        return;
    }

    const unsigned int fl = sector_cmd_flags(command);
    if (fl & ATAC_READ) {
        /* the host has read the data block */
        cur_lba += cur_block;
        cur_count -= cur_block;
        progress_count += cur_block;
        if (cur_count == 0) {
            /* end of the transfer: the registers show the last sector */
            update_address_registers(cur_lba - 1u);
            count = 0;
            if (cmd_ext) hob_count = 0;
            if (fl & ATAC_QUEUED) count = (uint16_t)((queue_tag << 3u) | 0x03u);
            status = IDE_STATUS_DRIVE_READY|IDE_STATUS_DRIVE_SEEK_COMPLETE;
            if (stream_se) status |= 0x20; /* SE: errors during Read Continuous, see the read stream error log */
            state = IDE_DEV_READY;
            allow_writing = true;
            if (dma_cmd) raise_irq(); /* PIO data-in has no interrupt after the last block */
            return;
        }

        /* the next block, as soon as it has come off the disk */
        cur_block = block_count();
        state = IDE_DEV_BUSY;
        status = IDE_STATUS_BUSY;
        schedule(media_access(cur_lba,cur_block,false,PIC_FullIndex()));
        return;
    }
    if (fl & ATAC_WRITE) {
        /* the drive has the data block, it goes to the write cache (or straight to the disk) */
        state = IDE_DEV_BUSY;
        status = IDE_STATUS_BUSY;
        {
            const double now = PIC_FullIndex();
            const bool last = (cur_count <= cur_block);
            /* written to the media before the command completes: FUA, WRITE VERIFY, Write-Read-Verify, write cache off,
             * a stream write with Flush on its last block. The other blocks of the command only have to be in the
             * sector buffer before the drive asks for the next one: if each had to be on the disk first, each would
             * miss its sector and wait for a revolution (Windows NT 3.1 turns the write cache off) */
            const bool verify = (fl & ATAC_WVERIFY) || wrv_applies(cur_block);
            const bool through = (fl & ATAC_FUA) || verify || !write_cache_on() ||
                ((fl & ATAC_STREAM) && (feature & 0x20u) && last);
            double written = media_access(cur_lba,cur_block,true,now + (instant ? 0 : IDE_HD_COMMAND_MS));
            if (verify && last && !instant) written += rev_ms; /* read back on the next revolution */
            double done = written;

            if (!(through && last) && !instant) {
                /* write behind: done when the data is in the cache (or sector buffer), unless it is full */
                mech_free_at = written;
                done = written - IDE_HD_WRITE_CACHE_SECTORS * sector_ms;
                if (done < now + IDE_HD_COMMAND_MS) done = now + IDE_HD_COMMAND_MS;
            }
            else if (mech_free_at < written) {
                mech_free_at = written;
            }
            schedule(done);
        }
        return;
    }

    switch (command) {
        case 0xEC: /* IDENTIFY */
            feature = 0;
            status = IDE_STATUS_DRIVE_READY|IDE_STATUS_DRIVE_SEEK_COMPLETE;
            state = IDE_DEV_READY;
            allow_writing = true;
            break;
        default: /* most commands: signal drive ready, return to ready state */
            /* NTS: Some MS-DOS CD-ROM drivers will loop endlessly if we never set "drive seek complete"
                    because they like to hit the device with DEVICE RESET (08h) whether or not it's
                a hard disk or CD-ROM drive */
            count = 0;
            drivehead &= 0xF0;
            lba[0] = 0;
            lba[1] = lba[2] = 0;
            status = IDE_STATUS_DRIVE_READY|IDE_STATUS_DRIVE_SEEK_COMPLETE;
            state = IDE_DEV_READY;
            allow_writing = true;
            break;
    }
}

/* the delayed part of an ATA command (data ready, written, seek complete, ...) */
void IDEATADevice::delayed_command() {
    if (xk == XK_IN_PENDING) {
        xk = XK_IN;
        xbuf_pos = 0;
        buf_load_block();
        data_phase_ready();
        return;
    }
    if (xk == XK_FINISH) {
        xk = XK_NONE;
        if (fin_err != 0) abort_with_error(fin_err);
        else command_ok();
        return;
    }

    const unsigned int fl = sector_cmd_flags(command);
    if (fl & (ATAC_READ|ATAC_VERIFY)) {
        read_block();
        return;
    }
    if (fl & ATAC_WRITE) {
        write_block();
        return;
    }

    switch (command) {
        case 0xEC:/*IDENTIFY DEVICE (CONTINUED) */
            state = IDE_DEV_DATA_READ;
            status = IDE_STATUS_DRQ|IDE_STATUS_DRIVE_READY|IDE_STATUS_DRIVE_SEEK_COMPLETE;
            generate_identify_device();
            prepare_read(0,512);
            count = 0x01;
            lba[0] = 0x00;
            feature = 0x00;
            lba[1] = 0x00;
            lba[2] = 0x00;
            raise_irq();
            break;
        default:
            /* seek, recalibrate, flush cache, power management: complete */
            state = IDE_DEV_READY;
            status = IDE_STATUS_DRIVE_READY|IDE_STATUS_DRIVE_SEEK_COMPLETE;
            allow_writing = true;
            raise_irq();
            break;
    }
}

void IDEATADevice::host_reset_complete() {
    IDEDevice::host_reset_complete();
    /* a reset wakes the device from sleep, the disk stays stopped until it is accessed */
    if (power == PWR_SLEEP) power = PWR_STANDBY;
    /* a software reset discards microcode segments and ends a self-test (a selective self-test goes on
     * if bit 3 of its feature flags says so) */
    ucode.clear();
    ucode_next = 0;
    xk = XK_NONE;
    dma_cmd = false;
    if (fill_kind != FILL_NONE) {
        /* a reset stops a fill in progress; what is written stays written */
        PIC_RemoveSpecificEvents(IDE_ATA_FillStep,IDEEventPack(controller->interface_index,slave?1u:0u).get());
        if (fill_kind == FILL_SCT) sct_status = 0x0008;
        fill_kind = FILL_NONE;
        sct_ws_background = false;
    }
    if (selftest_running && !((selftest_sub & 0x7Fu) == 4 && (selective_log[502] & 0x08u))) selftest_finish(0x20);
    if (revert_defaults) {
        write_cache = true;
        read_lookahead = true;
        mwdma_sel = udma_sel = -1;
        pio_mode = -1;
        wrv_enabled = false;
    }
}

void IDEATADevice::set_signature() {
    IDEDevice::set_signature();
}

Bitu IDEATAPICDROMDevice::data_read(Bitu iolen) {
    Bitu w = ~0u;

    if (state != IDE_DEV_DATA_READ)
        return 0xFFFFUL;

    if (!(status & IDE_STATUS_DRQ)) {
        LOG_MSG("IDE: Data read when DRQ=0\n");
        return 0xFFFFUL;
    }

    if (sector_i >= sector_total)
        return 0xFFFFUL;

    if (iolen >= 4) {
        w = host_readd(sector+sector_i);
        sector_i += 4;
    }
    else if (iolen >= 2) {
        w = host_readw(sector+sector_i);
        sector_i += 2;
    }
    /* NTS: Some MS-DOS CD-ROM drivers like OAKCDROM.SYS use byte-wide I/O for the initial identification */
    else if (iolen == 1) {
        w = sector[sector_i++];
    }

    if (sector_i >= sector_total)
        io_completion();

    return w;
}

static const uint16_t ReadCDTransferSectorSizeTable[5/*SectorType-1*/][0x20/*READ CD byte 9 >> 3*/] = {
        /* Sector type 0: Any
         * Sector type 1: CDDA */
        {
                0,    /* 00h */ 0,    /* 08h */ 2352, /* 10h */ 2352, /* 18h */
                2352, /* 20h */ 2352, /* 28h */ 2352, /* 30h */ 2352, /* 38h */
                2352, /* 40h */ 2352, /* 48h */ 2352, /* 50h */ 2352, /* 58h */
                2352, /* 60h */ 2352, /* 68h */ 2352, /* 70h */ 2352, /* 78h */
                0,    /* 80h */ 0,    /* 88h */ 2352, /* 90h */ 2352, /* 98h */
                2352, /* A0h */ 2352, /* A8h */ 2352, /* B0h */ 2352, /* B8h */
                2352, /* C0h */ 2352, /* C8h */ 2352, /* D0h */ 2352, /* D8h */
                2352, /* E0h */ 2352, /* E8h */ 2352, /* F0h */ 2352  /* F8h */
        },
        /* Sector type 2: Mode 1 */
        {
                0,    /* 00h */ 0,    /* 08h */ 2048, /* 10h */ 2336, /* 18h */
                4,    /* 20h */ 0,    /* 28h */ 2052, /* 30h */ 2340, /* 38h */
                0,    /* 40h */ 0,    /* 48h */ 2048, /* 50h */ 2336, /* 58h */
                4,    /* 60h */ 0,    /* 68h */ 2052, /* 70h */ 2340, /* 78h */
                0,    /* 80h */ 0,    /* 88h */ 0,    /* 90h */ 0,    /* 98h */
                16,   /* A0h */ 0,    /* A8h */ 2064, /* B0h */ 2352, /* B8h */
                0,    /* C0h */ 0,    /* C8h */ 0,    /* D0h */ 0,    /* D8h */
                16,   /* E0h */ 0,    /* E8h */ 2064, /* F0h */ 2352  /* F8h */
        },
        /* Sector type 3: Mode 2 formless */
        {
                0,    /* 00h */ 0,    /* 08h */ 2336, /* 10h */ 2336, /* 18h */
                4,    /* 20h */ 0,    /* 28h */ 2340, /* 30h */ 2340, /* 38h */
                0,    /* 40h */ 0,    /* 48h */ 2336, /* 50h */ 2336, /* 58h */
                4,    /* 60h */ 4,    /* 68h */ 12,   /* 70h */ 12,   /* 78h */
                0,    /* 80h */ 0,    /* 88h */ 0,    /* 90h */ 0,    /* 98h */
                16,   /* A0h */ 0,    /* A8h */ 2352, /* B0h */ 2352, /* B8h */
                0,    /* C0h */ 0,    /* C8h */ 0,    /* D0h */ 0,    /* D8h */
                16,   /* E0h */ 0,    /* E8h */ 2352, /* F0h */ 2352  /* F8h */
        },
        /* Sector type 4: Mode 2 form 1 */
        {
                0,    /* 00h */ 0,    /* 08h */ 2048, /* 10h */ 2328, /* 18h */
                4,    /* 20h */ 0,    /* 28h */ 0,    /* 30h */ 0,    /* 38h */
                8,    /* 40h */ 0,    /* 48h */ 2056, /* 50h */ 2336, /* 58h */
                12,   /* 60h */ 0,    /* 68h */ 2060, /* 70h */ 2340, /* 78h */
                0,    /* 80h */ 0,    /* 88h */ 0,    /* 90h */ 0,    /* 98h */
                16,   /* A0h */ 0,    /* A8h */ 0,    /* B0h */ 0,    /* B8h */
                0,    /* C0h */ 0,    /* C8h */ 0,    /* D0h */ 0,    /* D8h */
                24,   /* E0h */ 0,    /* E8h */ 2072, /* F0h */ 2352  /* F8h */
        },
        /* Sector type 5: Mode 2 form 2 */
        {
                0,    /* 00h */ 0,    /* 08h */ 2328, /* 10h */ 2328, /* 18h */
                4,    /* 20h */ 0,    /* 28h */ 0,    /* 30h */ 0,    /* 38h */
                8,    /* 40h */ 0,    /* 48h */ 2336, /* 50h */ 2336, /* 58h */
                12,   /* 60h */ 0,    /* 68h */ 2340, /* 70h */ 2340, /* 78h */
                0,    /* 80h */ 0,    /* 88h */ 0,    /* 90h */ 0,    /* 98h */
                16,   /* A0h */ 0,    /* A8h */ 0,    /* B0h */ 0,    /* B8h */
                0,    /* C0h */ 0,    /* C8h */ 0,    /* D0h */ 0,    /* D8h */
                24,   /* E0h */ 0,    /* E8h */ 2352, /* F0h */ 2352  /* F8h */
        }
};

/* READ CD / READ CD MSF: parse the command */
bool IDEATAPICDROMDevice::read_cd_begin() {
    rcd_type = (atapi_cmd[1] >> 2) & 7u;    /* expected sector type */
    rcd_flags = atapi_cmd[9];               /* SYNC=[7:7] HeaderCodes=[6:5] UserData=[4:4] EDCECC=[3:3] ErrorField=[2:1] */
    rcd_sub = atapi_cmd[10] & 7u;           /* sub-channel: 0 none, 1 raw P-W, 2 formatted Q, 4 corrected R-W */

    if (rcd_type > 5 || ((rcd_flags >> 1) & 3u) == 3 ||
        (rcd_sub != 0 && rcd_sub != 1 && rcd_sub != 2 && rcd_sub != 4)) {
        set_sense(0x05,0x24); /* Invalid Field in CDB */
        return false;
    }

    /* a combination of fields that no sector of the expected type has */
    if (rcd_type >= 2 && (rcd_flags >> 3) != 0 && ReadCDTransferSectorSizeTable[rcd_type-1][rcd_flags >> 3] == 0) {
        set_sense(0x05,0x24);
        return false;
    }

    if (atapi_cmd[0] == 0xB9) {
        const Bitu s = ((Bitu)atapi_cmd[3] * 60u + atapi_cmd[4]) * 75u + atapi_cmd[5];
        const Bitu e = ((Bitu)atapi_cmd[6] * 60u + atapi_cmd[7]) * 75u + atapi_cmd[8];
        if (s < 150u || e < s) {
            set_sense(0x05,0x24);
            return false;
        }
        LBA = s - 150u;
        TransferLength = e - s;
    }
    else {
        LBA = ((Bitu)atapi_cmd[2] << 24UL) | ((Bitu)atapi_cmd[3] << 16UL) | ((Bitu)atapi_cmd[4] << 8UL) | ((Bitu)atapi_cmd[5] << 0UL);
        TransferLength = ((Bitu)atapi_cmd[6] << 16UL) | ((Bitu)atapi_cmd[7] << 8UL) | ((Bitu)atapi_cmd[8]);
    }

    return true;
}

/* READ CD: one sector with the fields asked for, in the order MMC gives them: sync, header,
 * sub-header, user data, EDC/ECC, C2 error information, sub-channel. Returns the number of
 * bytes, or -1 (sense set). */
int IDEATAPICDROMDevice::read_cd_sector(Bitu lba,unsigned char *out) {
    CDROM_Interface *cdrom = getMSCDEXDrive();
    unsigned char *w = out;
    uint8_t raw[2352];
    int kind; /* 1 CD-DA, 2 Mode 1, 3 Mode 2 formless, 4 Mode 2 Form 1, 5 Mode 2 Form 2 */

    if (cdrom == NULL) {
        set_sense(0x02,0x3A,0x01);
        return -1;
    }

    const int mode = cdrom->GetSectorMode((unsigned long)lba);
    if (mode < 0) {
        set_sense_lba(0x05,0x21,lba); /* Logical Block Address out of range */
        return -1;
    }

    const bool bad = cdrom->SectorHasBadEDC((unsigned long)lba);

    /* a bad sector of the image is in raw[] even if the function fails because of the intermediate field */
    if (cdrom->ReadSectorsHost(raw,true,(unsigned long)lba,1) || (bad && no_ecc)) {
        if (mode == 0) kind = 1;
        else if (raw[15] == 2) {
            /* CD-ROM XA (Form 1/2) sectors have the sub-header twice */
            if (memcmp(raw + 16,raw + 20,4) == 0) kind = (raw[18] & 0x20) ? 5 : 4;
            else kind = 3;
        }
        else kind = 2;
    }
    else {
        /* the image has only the user data: make up the rest of the sector. A raw image fails
         * the raw read for a sector recorded as bad too (CDROM_Interface_Image::ReadSectorsHost:
         * non-zero intermediate field); SectorHasBadEDC below turns that into the read error, so
         * the made-up sector never hides it (SafeDisc checks that its signature sectors fail) */
        uint8_t data[2048];
        if (mode == 0 || !cdrom->ReadSectorsHost(data,false,(unsigned long)lba,1)) {
            set_sense(0x03,0x11); /* Medium Error: Unrecovered Read Error */
            return -1;
        }
        CDROM_EncodeSector(raw,(unsigned long)lba,data,mode == 2);
        kind = (mode == 2) ? 4 : 2;
    }

    if (rcd_type != 0 && rcd_type != kind) {
        set_sense(0x05,0x64); /* Illegal Mode For This Track */
        return -1;
    }

    const uint8_t f = rcd_flags;

    /* user data or EDC/ECC of a sector the drive cannot correct: the read fails (the read error
     * recovery page has no TB, so the drive does not transfer the block anyway). With DCR the
     * drive does not look at the EDC. */
    if (kind != 1 && (f & 0x18) && bad && !no_ecc) {
        set_sense_read_error(lba);
        LOG(LOG_MISC,LOG_DEBUG)("ATAPI: READ CD at %lu: uncorrectable sector (bad EDC)",(unsigned long)lba);
        return -1;
    }
    if (kind == 1) {
        /* CD-DA: any of the data fields means the 2352 bytes of audio */
        if (f & 0xF8) {
            memcpy(w,raw,2352);
            w += 2352;
        }
    }
    else {
        if ((f >> 3) != 0 && ReadCDTransferSectorSizeTable[kind-1][f >> 3] == 0) {
            set_sense(0x05,0x24);
            return -1;
        }

        if (f & 0x80) { memcpy(w,raw,12); w += 12; }                                   /* sync */
        if (f & 0x20) { memcpy(w,raw + 12,4); w += 4; }                                /* header */
        if ((f & 0x40) && (kind == 4 || kind == 5)) { memcpy(w,raw + 16,8); w += 8; }  /* sub-header */
        switch (kind) {
            case 2: /* Mode 1 */
                if (f & 0x10) { memcpy(w,raw + 16,2048); w += 2048; }
                if (f & 0x08) { memcpy(w,raw + 2064,288); w += 288; }  /* EDC, zero, ECC */
                break;
            case 3: /* Mode 2 formless */
                if (f & 0x10) { memcpy(w,raw + 16,2336); w += 2336; }
                break;
            case 4: /* Mode 2 Form 1 */
                if (f & 0x10) { memcpy(w,raw + 24,2048); w += 2048; }
                if (f & 0x08) { memcpy(w,raw + 2072,280); w += 280; }  /* EDC, ECC */
                break;
            case 5: /* Mode 2 Form 2 (the user data includes the spare/EDC bytes) */
                if (f & 0x10) { memcpy(w,raw + 24,2328); w += 2328; }
                break;
        }
    }

    /* C2 error information: no errors (294 bytes), plus the block error byte and a pad byte. An image
     * does not have it, and a sector recorded with a wrong EDC is correct for the CIRC, where C2 belongs. */
    const unsigned int ef = (f >> 1) & 3u;
    if (ef == 1) { memset(w,0,294); w += 294; }
    else if (ef == 2) { memset(w,0,296); w += 296; }

    /* sub-channel: the Q channel tells the position, from the table of contents */
    if (rcd_sub != 0) {
        uint8_t q[12];
        int first,last,track = 1;
        unsigned char attr = (kind == 1) ? 0x00 : 0x40;
        Bitu tstart = 0;
        TMSF leadOut;

        if (cdrom->GetAudioTracks(first,last,leadOut)) {
            for (int t=first;t <= last;t++) {
                TMSF s;
                unsigned char a;
                if (!cdrom->GetAudioTrackInfo(t,s,a)) continue;
                const Bitu st = ((Bitu)s.min * 60u + s.sec) * 75u + s.fr - 150u;
                if (lba >= st) {
                    track = t;
                    attr = a;
                    tstart = st;
                }
            }
        }

        const Bitu rel = lba - tstart,abs = lba + 150u;
        q[0] = (uint8_t)((attr & 0xF0u) | 0x01u);  /* CONTROL, ADR 1 (position) */
        q[1] = cd_bcd((unsigned int)track);
        q[2] = cd_bcd(1);
        q[3] = cd_bcd((unsigned int)(rel / (75u * 60u)));
        q[4] = cd_bcd((unsigned int)((rel / 75u) % 60u));
        q[5] = cd_bcd((unsigned int)(rel % 75u));
        q[6] = 0;
        q[7] = cd_bcd((unsigned int)(abs / (75u * 60u)));
        q[8] = cd_bcd((unsigned int)((abs / 75u) % 60u));
        q[9] = cd_bcd((unsigned int)(abs % 75u));
        const uint16_t crc = cd_q_crc(q);
        q[10] = (uint8_t)(crc >> 8u);
        q[11] = (uint8_t)crc;

        if (rcd_sub == 2) {
            /* formatted Q */
            memcpy(w,q,12);
            memset(w + 12,0,4);
            w += 16;
        }
        else if (rcd_sub == 1) {
            /* raw P-W: one bit of each channel per byte, P in bit 7, Q in bit 6, R-W empty */
            for (unsigned int i=0;i < 96;i++)
                w[i] = (uint8_t)(((q[i >> 3u] >> (7u - (i & 7u))) & 1u) << 6u);
            w += 96;
        }
        else {
            /* R-W: no CD+G or CD-TEXT data */
            memset(w,0,96);
            w += 96;
        }
    }

    return (int)(w - out);
}

bool IDEATAPICDROMDevice::read_cd_sectors(Bitu lba,Bitu count,Bitu &bytes) {
    bytes = 0;
    for (Bitu i=0;i < count;i++) {
        const int n = read_cd_sector(lba + i,sector + bytes);
        if (n < 0) return false;
        bytes += (Bitu)n;
    }
    return true;
}

/* the PACKET command has been received */

/* ------------------------------------------------------------------------------------------
 * ATAPI CD-ROM: packet commands of MMC/SFF-8020i not handled above, and the ATA-level feature sets
 * of a packet device (Removable Media Status Notification, transfer modes, PACKET with DMA)
 * ------------------------------------------------------------------------------------------ */

bool IDEATAPICDROMDevice::has_dma() const {
    return controller != NULL && (controller->bm != NULL || controller->sata != NULL);
}

void IDEATAPICDROMDevice::execute_device_diagnostic() {
    IDEDevice::execute_device_diagnostic();
    /* Removable Media Status Notification is disabled by EXECUTE DEVICE DIAGNOSTIC and resets */
    rmsn_enabled = rmsn_mc = rmsn_mcr = false;
}

static Bitu atapi_msf2lba(const TMSF &m) {
    const Bitu f = ((Bitu)m.min * 60u + m.sec) * 75u + m.fr;
    return f >= 150u ? f - 150u : 0u;
}

/* first sector of a track and the first sector after it */
static bool atapi_track_range(CDROM_Interface *cd,int track,Bitu &start,Bitu &end) {
    int first,last;
    TMSF lo,ts,te;
    unsigned char attr;

    if (cd == NULL || !cd->GetAudioTracks(first,last,lo)) return false;
    if (track < first || track > last) return false;
    if (!cd->GetAudioTrackInfo(track,ts,attr)) return false;
    te = lo;
    if (track < last && !cd->GetAudioTrackInfo(track + 1,te,attr)) te = lo;
    start = atapi_msf2lba(ts);
    end = atapi_msf2lba(te);
    return end > start;
}

/* data from the host for a packet command (MODE SELECT, WRITE BUFFER, SET STREAMING) */
void IDEATAPICDROMDevice::atapi_data_out(Bitu len) {
    if (!dma_cmd && len > host_maximum_byte_count) len = host_maximum_byte_count;
    if (len > sizeof(sector)) len = sizeof(sector);
    if (len == 0) {
        atapi_done();
        return;
    }
    lba[2] = (uint16_t)(len >> 8u);
    lba[1] = (uint16_t)(len & 0xFFu);
    prepare_write(0,(len + 1u) & ~((Bitu)1u));
    feature = 0x00;
    count = 0x00; /* data from the host */
    state = IDE_DEV_DATA_WRITE;
    status = IDE_STATUS_DRIVE_READY|IDE_STATUS_DRQ|IDE_STATUS_DRIVE_SEEK_COMPLETE;
    allow_writing = true;
    data_phase_ready();
}

/* READ HEADER (MMC-1/2): the data mode and address of a sector */
void IDEATAPICDROMDevice::read_header() {
    CDROM_Interface *cd = getMSCDEXDrive();
    const unsigned int alloc = ((unsigned int)atapi_cmd[7] << 8u) | atapi_cmd[8];
    const Bitu l = ((Bitu)atapi_cmd[2] << 24u) | ((Bitu)atapi_cmd[3] << 16u) | ((Bitu)atapi_cmd[4] << 8u) | atapi_cmd[5];
    const int mode = (cd != NULL) ? cd->GetSectorMode((unsigned long)l) : -1;

    if (mode < 0 || l >= atapi_capacity(cd)) {
        set_sense(0x05,0x21);           /* LBA out of range */
        atapi_fail();
        return;
    }
    if (mode == 0) {
        set_sense(0x05,0x64);           /* illegal mode for this track: CD-DA has no header */
        atapi_fail();
        return;
    }
    memset(sector,0,8);
    sector[0] = (unsigned char)mode;
    if (atapi_cmd[1] & 2u) {
        const Bitu f = l + 150u;
        sector[5] = (unsigned char)(f / (60u * 75u));
        sector[6] = (unsigned char)((f / 75u) % 60u);
        sector[7] = (unsigned char)(f % 75u);
    }
    else {
        sector[4] = (unsigned char)(l >> 24u); sector[5] = (unsigned char)(l >> 16u);
        sector[6] = (unsigned char)(l >> 8u); sector[7] = (unsigned char)l;
    }
    atapi_data_in(MIN((Bitu)8u,(Bitu)alloc));
}

/* READ FORMAT CAPACITIES: a CD-ROM is formatted media of 2048-byte blocks */
void IDEATAPICDROMDevice::read_format_capacities() {
    CDROM_Interface *cd = getMSCDEXDrive();
    const unsigned int alloc = ((unsigned int)atapi_cmd[7] << 8u) | atapi_cmd[8];
    const bool present = !tray_open && cd != NULL && cd->class_id != CDROM_Interface::INTERFACE_TYPE::ID_FAKE;
    const Bitu blocks = present ? atapi_capacity(cd) : 360000u;

    memset(sector,0,12);
    sector[3] = 8;
    sector[4] = (unsigned char)(blocks >> 24u); sector[5] = (unsigned char)(blocks >> 16u);
    sector[6] = (unsigned char)(blocks >> 8u); sector[7] = (unsigned char)blocks;
    sector[8] = present ? 0x02 : 0x03;  /* formatted media, or no media present (maximum capacity) */
    sector[10] = 0x08;                  /* 2048 bytes per block */
    atapi_data_in(MIN((Bitu)12u,(Bitu)alloc));
}

/* GET PERFORMANCE (MMC-3): the read speed at the start and end of the disc */
void IDEATAPICDROMDevice::get_performance() {
    CDROM_Interface *cd = getMSCDEXDrive();
    const unsigned int maxdesc = ((unsigned int)atapi_cmd[8] << 8u) | atapi_cmd[9];
    const unsigned int type = atapi_cmd[10];
    const bool write = (atapi_cmd[1] & 4u) != 0;

    memset(sector,0,8 + 16);
    if (type != 0x00 && type != 0x03) {
        set_sense(0x05,0x24);
        atapi_fail();
        return;
    }
    Bitu len = 8;
    if (type == 0x00 && !write && maxdesc != 0) {
        const Bitu cap = atapi_capacity(cd);
        const Bitu last = cap ? cap - 1u : 0u;
        const uint32_t s0 = (uint32_t)(cd_speed_x(0) * 176.4 + 0.5);
        const uint32_t s1 = (uint32_t)(cd_speed_x(last) * 176.4 + 0.5);
        unsigned char *d = sector + 8;
        d[4] = (unsigned char)(s0 >> 24u); d[5] = (unsigned char)(s0 >> 16u); d[6] = (unsigned char)(s0 >> 8u); d[7] = (unsigned char)s0;
        d[8] = (unsigned char)(last >> 24u); d[9] = (unsigned char)(last >> 16u); d[10] = (unsigned char)(last >> 8u); d[11] = (unsigned char)last;
        d[12] = (unsigned char)(s1 >> 24u); d[13] = (unsigned char)(s1 >> 16u); d[14] = (unsigned char)(s1 >> 8u); d[15] = (unsigned char)s1;
        len += 16;
    }
    /* type 03h (write speed): a CD-ROM drive does not write */
    sector[3] = (unsigned char)(len - 4u);
    sector[4] = write ? 0x02 : 0x00;
    atapi_data_in(len);
}

/* SET STREAMING (MMC-3): the performance descriptor has been received */
void IDEATAPICDROMDevice::set_streaming_done() {
    const unsigned char *d = sector;
    if ((sector_total < 28u) || atapi_cmd[8] != 0x00) {
        set_sense(0x05,0x26); /* invalid field in parameter list */
        atapi_fail();
        return;
    }
    if (d[0] & 0x04) {
        /* Restore Drive Defaults */
        cur_speed = max_speed;
    }
    else {
        const uint32_t size = ((uint32_t)d[12] << 24u) | ((uint32_t)d[13] << 16u) | ((uint32_t)d[14] << 8u) | d[15];
        const uint32_t ms = ((uint32_t)d[16] << 24u) | ((uint32_t)d[17] << 16u) | ((uint32_t)d[18] << 8u) | d[19];
        if (ms != 0) {
            const double kbps = (double)size * 1000.0 / (double)ms;
            unsigned int x = (unsigned int)((kbps + 88.0) / 176.4);
            if (x < 1) x = 1;
            if (x > max_speed) x = max_speed;
            cur_speed = x;
        }
    }
    LOG(LOG_MISC,LOG_DEBUG)("ATAPI CD-ROM: SET STREAMING read speed %ux",cur_speed);
    atapi_done();
}

/* READ BUFFER (SPC): the drive's 64KB buffer, and the echo buffer */
void IDEATAPICDROMDevice::read_buffer() {
    const unsigned int mode = atapi_cmd[1] & 0x1Fu;
    const Bitu off = ((Bitu)atapi_cmd[3] << 16u) | ((Bitu)atapi_cmd[4] << 8u) | atapi_cmd[5];
    const Bitu alloc = ((Bitu)atapi_cmd[6] << 16u) | ((Bitu)atapi_cmd[7] << 8u) | atapi_cmd[8];
    const Bitu cap = cd_buffer.size();

    if (atapi_cmd[2] != 0) { set_sense(0x05,0x24); atapi_fail(); return; }
    switch (mode) {
        case 0x00: /* combined header and data */
        case 0x02: /* data */
        case 0x0A: /* echo buffer */
            {
                const Bitu hdr = (mode == 0x00) ? 4u : 0u;
                const Bitu bcap = (mode == 0x0A) ? 512u : cap;
                if (off > bcap) { set_sense(0x05,0x24); atapi_fail(); return; }
                Bitu n = MIN(alloc,(Bitu)sizeof(sector));
                memset(sector,0,n);
                if (hdr && n >= 4) { sector[1] = (unsigned char)(bcap >> 16u); sector[2] = (unsigned char)(bcap >> 8u); sector[3] = (unsigned char)bcap; }
                for (Bitu i=hdr;i < n && off + i - hdr < bcap;i++) sector[i] = cd_buffer[off + i - hdr];
                atapi_data_in(n);
            }
            break;
        case 0x03: /* descriptor */
            memset(sector,0,4);
            sector[1] = (unsigned char)(cap >> 16u); sector[2] = (unsigned char)(cap >> 8u); sector[3] = (unsigned char)cap;
            atapi_data_in(MIN((Bitu)4u,alloc));
            break;
        case 0x0B: /* echo buffer descriptor */
            memset(sector,0,4);
            sector[2] = 0x02; sector[3] = 0x00; /* 512 bytes */
            atapi_data_in(MIN((Bitu)4u,alloc));
            break;
        default:
            set_sense(0x05,0x24);
            atapi_fail();
            break;
    }
}

/* WRITE BUFFER: the data has been received */
void IDEATAPICDROMDevice::write_buffer_done() {
    const unsigned int mode = atapi_cmd[1] & 0x1Fu;
    const Bitu off = ((Bitu)atapi_cmd[3] << 16u) | ((Bitu)atapi_cmd[4] << 8u) | atapi_cmd[5];
    const Bitu hdr = (mode == 0x00) ? 4u : 0u;

    for (Bitu i=hdr;i < sector_total && off + i - hdr < cd_buffer.size();i++) cd_buffer[off + i - hdr] = sector[i];
    atapi_done();
}

/* GET MEDIA STATUS (DAh) with Removable Media Status Notification enabled */
static uint8_t atapi_media_status_bits(IDEATAPICDROMDevice *d) {
    CDROM_Interface *cd = d->getMSCDEXDrive();
    const bool present = !d->tray_open && cd != NULL && cd->class_id != CDROM_Interface::INTERFACE_TYPE::ID_FAKE;
    uint8_t e = 0;

    if (!present) e |= 0x02;            /* NM: no media */
    if (d->rmsn_mcr) e |= 0x08;         /* MCR: media change request (eject button) */
    if (d->rmsn_mc && present) e |= 0x20; /* MC: media inserted since the last GET MEDIA STATUS */
    if (present) e |= 0x40;             /* WP: a CD-ROM is write protected */
    d->rmsn_mc = d->rmsn_mcr = false;
    return e;
}

void IDEATAPICDROMDevice::atapi_cmd_completion() {
    /* the error of an earlier command ends with the next one, or MODE SENSE, READ TOC and others would
     * fail with it. (GET EVENT STATUS NOTIFICATION is polled by the system, maybe before REQUEST SENSE.) */
    if (atapi_cmd[0] != 0x03 && atapi_cmd[0] != 0x4A) set_sense(0);

    /* LOAD/UNLOAD MEDIUM of a drive with one slot is START STOP UNIT with LoEj */
    if (atapi_cmd[0] == 0xA6) {
        if (atapi_cmd[8] != 0) {
            set_sense(0x05,0x24); /* invalid field in CDB: there is only slot 0 */
            atapi_fail();
            return;
        }
        if (!(atapi_cmd[4] & 0x02)) {
            /* LoUnlo=0: abort a changer operation, there is none */
            atapi_done();
            return;
        }
        const unsigned char immed = atapi_cmd[1] & 1u,start = atapi_cmd[4] & 1u;
        memset(atapi_cmd,0,sizeof(atapi_cmd));
        atapi_cmd[0] = 0x1B;
        atapi_cmd[1] = immed;
        atapi_cmd[4] = (unsigned char)(0x02u | start);
    }

    const double now = PIC_FullIndex();
    const double overhead = faked_command ? 0.000001 : (instant ? 0.01 : IDE_CD_COMMAND_MS);
    const uint8_t op = atapi_cmd[0];
    CDROM_Interface *cdrom = getMSCDEXDrive();
    double at = now + overhead;

#if 0
    LOG_MSG("ATAPI command %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x to_host=%u\n",
        atapi_cmd[ 0],atapi_cmd[ 1],atapi_cmd[ 2],atapi_cmd[ 3],atapi_cmd[ 4],atapi_cmd[ 5],
        atapi_cmd[ 6],atapi_cmd[ 7],atapi_cmd[ 8],atapi_cmd[ 9],atapi_cmd[10],atapi_cmd[11],
        atapi_to_host);
#endif

    /* DRQ data blocks of READ: as many sectors as fit the buffer and the byte count limit */
    auto plan_chunk = [&](Bitu per) {
        TransferLengthRemaining = TransferLength;
        if (TransferLength > sector_transfer_limit)
            TransferLength = sector_transfer_limit;
        Bitu fit = (dma_cmd ? (Bitu)sizeof(sector) : MIN((Bitu)sizeof(sector),(Bitu)host_maximum_byte_count)) / per;
        if (fit == 0) fit = 1;
        if (TransferLength > fit) TransferLength = fit;
        TransferLength = readable_sectors(LBA,TransferLength);
        TransferLengthRemaining -= TransferLength;
        LBAnext = LBA;
    };

    switch (op) {
        case 0x00: /* TEST UNIT READY */
            if (common_spinup_response(/*spin up*/false,/*wait*/false))
                set_sense(0); /* <- nothing wrong */
            if (sense[2] & 0xF) atapi_fail();
            else atapi_done();
            return;
        case 0x4A: /* GET EVENT STATUS NOTIFICATION (not held up by unit attention) */
            get_event_status_notification();
            return;
        case 0x46: /* GET CONFIGURATION (not held up by unit attention) */
            get_configuration();
            return;
        case 0xBB: /* SET CD SPEED */
            set_cd_speed();
            return;
        case 0x23: /* READ FORMAT CAPACITIES */
            read_format_capacities();
            return;
        case 0xAC: /* GET PERFORMANCE */
            get_performance();
            return;
        case 0x3C: /* READ BUFFER */
            read_buffer();
            return;
        case 0x3B: /* WRITE BUFFER */
            {
                const unsigned int mode = atapi_cmd[1] & 0x1Fu;
                const Bitu off = ((Bitu)atapi_cmd[3] << 16u) | ((Bitu)atapi_cmd[4] << 8u) | atapi_cmd[5];
                const Bitu len = ((Bitu)atapi_cmd[6] << 16u) | ((Bitu)atapi_cmd[7] << 8u) | atapi_cmd[8];
                const Bitu cap = (mode == 0x0A) ? 512u : cd_buffer.size();
                const Bitu hdr = (mode == 0x00) ? 4u : 0u;
                /* microcode download (modes 04h-07h) is not supported */
                if ((mode != 0x00 && mode != 0x02 && mode != 0x0A) || atapi_cmd[2] != 0 || off + (len > hdr ? len - hdr : 0) > cap) {
                    set_sense(0x05,0x24);
                    atapi_fail();
                    return;
                }
                set_sense(0);
                atapi_data_out(len);
            }
            return;
        case 0xB6: /* SET STREAMING */
            {
                const Bitu len = ((Bitu)atapi_cmd[9] << 8u) | atapi_cmd[10];
                set_sense(0);
                if (len == 0) { atapi_done(); return; }
                atapi_data_out(len);
            }
            return;
        case 0x1D: /* SEND DIAGNOSTIC */
            {
                const Bitu plen = ((Bitu)atapi_cmd[3] << 8u) | atapi_cmd[4];
                if (!(atapi_cmd[1] & 0x04u) && plen != 0) {
                    set_sense(0x05,0x24); /* no diagnostic pages */
                    atapi_fail();
                    return;
                }
                set_sense(0);
                /* the self-test checks the drive mechanics */
                if (atapi_cmd[1] & 0x04u) at += (instant || faked_command) ? 0.0 : 500.0;
            }
            count = 0x02;
            state = IDE_DEV_ATAPI_BUSY;
            status = IDE_STATUS_BUSY;
            schedule(at);
            return;
        case 0x03: /* REQUEST SENSE */
        case 0x12: /* INQUIRY */
        case 0x1A: /* MODE SENSE(6) */
        case 0x5A: /* MODE SENSE(10) */
        case 0x1E: /* PREVENT ALLOW MEDIUM REMOVAL */
        case 0xBD: /* MECHANISM STATUS */
        case 0x15: /* MODE SELECT(6) */
        case 0x55: /* MODE SELECT(10) */
            break;
        case 0x1B: /* START/STOP UNIT */
            {
                const bool IMMED = !!(atapi_cmd[1] & 1);
                const bool START = !!(atapi_cmd[4] & 0x01);
                const bool LOEJ = !!(atapi_cmd[4] & 0x02);
                const unsigned char POWER = atapi_cmd[4] >> 4u;

                /* the tray is locked: the disc does not come out */
                if (POWER == 0 && LOEJ && !START && locked) {
                    set_sense(0x05,0x53,0x02); /* Medium Removal Prevented */
                    atapi_fail();
                    return;
                }
                set_sense(0);

                /* the tray moves or the disc spins up before the command completes, unless IMMED */
                if (!IMMED && !instant && !faked_command) {
                    if (POWER == 0 && LOEJ) at += tray_time;
                    else if ((POWER == 0 && START) || POWER == 1) {
                        if (loading_mode == LOAD_IDLE) at += spinup_time;
                    }
                }
            }
            break;
        case 0x25: /* READ CAPACITY */
        case 0x28: /* READ(10) */
        case 0xA8: /* READ(12) */
        case 0xBE: /* READ CD */
        case 0xB9: /* READ CD MSF */
        case 0x2B: /* SEEK */
        case 0x42: /* READ SUB-CHANNEL */
        case 0x43: /* READ TOC */
        case 0x45: /* PLAY AUDIO(10) */
        case 0x47: /* PLAY AUDIO MSF */
        case 0x4B: /* PAUSE/RESUME */
        case 0x4E: /* STOP PLAY/SCAN */
        case 0x51: /* READ DISC INFORMATION */
        case 0x52: /* READ TRACK INFORMATION */
        case 0x01: /* REZERO UNIT (SFF-8020i) */
        case 0x2F: /* VERIFY(10) */
        case 0x44: /* READ HEADER */
        case 0x48: /* PLAY AUDIO TRACK/INDEX */
        case 0x49: /* PLAY TRACK RELATIVE(10) */
        case 0xA5: /* PLAY AUDIO(12) */
        case 0xA9: /* PLAY TRACK RELATIVE(12) */
        case 0xBA: /* SCAN */
        case 0xA7: /* SET READ AHEAD */
            /* these need a disc, and wait for it to spin up */
            if (!common_spinup_response(/*spin up*/true,/*wait*/true)) {
                atapi_fail();
                return;
            }
            set_sense(0); /* <- nothing wrong */
            cdrom = getMSCDEXDrive();
            break;
        default:
            /* we don't know the command, immediately return an error */
            LOG_MSG("Unknown ATAPI command %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x\n",
                atapi_cmd[ 0],atapi_cmd[ 1],atapi_cmd[ 2],atapi_cmd[ 3],atapi_cmd[ 4],atapi_cmd[ 5],
                atapi_cmd[ 6],atapi_cmd[ 7],atapi_cmd[ 8],atapi_cmd[ 9],atapi_cmd[10],atapi_cmd[11]);
            set_sense(0x05,0x20); /* Invalid Command Operation Code */
            atapi_fail();
            return;
    }

    switch (op) {
        case 0x28: /* READ(10) */
        case 0xA8: /* READ(12) */
            {
                LBA = ((Bitu)atapi_cmd[2] << 24UL) | ((Bitu)atapi_cmd[3] << 16UL) | ((Bitu)atapi_cmd[4] << 8UL) | ((Bitu)atapi_cmd[5] << 0UL);
                if (op == 0x28)
                    TransferLength = ((Bitu)atapi_cmd[7] << 8) | ((Bitu)atapi_cmd[8]);
                else
                    TransferLength = ((Bitu)atapi_cmd[6] << 24UL) | ((Bitu)atapi_cmd[7] << 16UL) | ((Bitu)atapi_cmd[8] << 8UL) | ((Bitu)atapi_cmd[9]);

                /* NTS: In case you're wondering, it's legal to issue READ(10) with transfer length == 0.
                   MSCDEX.EXE does it when starting up, for example */
                if (TransferLength == 0) {
                    atapi_done();
                    return;
                }

                const Bitu cap = atapi_capacity(cdrom);
                if (LBA >= cap || LBA + TransferLength > cap) {
                    set_sense(0x05,0x21); /* Logical Block Address out of range */
                    atapi_fail();
                    return;
                }
                if (cdrom->GetSectorMode((unsigned long)LBA) == 0) {
                    set_sense_lba(0x05,0x64,LBA); /* Illegal Mode For This Track (CD-DA) */
                    atapi_fail();
                    return;
                }

                plan_chunk(2048);
                at = cd_access(LBA,TransferLength,at);
            }
            break;
        case 0xBE: /* READ CD */
        case 0xB9: /* READ CD MSF */
            if (!read_cd_begin()) {
                atapi_fail();
                return;
            }
            /* NTS: This is required to work correctly with Windows NT 4.0. Windows NT will emit a READ CD
             *      command at startup with transfer length == 0. If an error is returned, NT ignores the
             *      CD-ROM drive entirely and acts like it's in a perpetual error state. */
            if (TransferLength == 0) {
                atapi_done();
                return;
            }
            if (LBA >= atapi_capacity(cdrom)) {
                set_sense(0x05,0x21);
                atapi_fail();
                return;
            }
            plan_chunk(IDE_CD_MAX_READCD_SECTOR);
            at = cd_access(LBA,TransferLength,at);
            break;
        case 0x2B: /* SEEK */
            LBA = ((Bitu)atapi_cmd[2] << 24UL) | ((Bitu)atapi_cmd[3] << 16UL) | ((Bitu)atapi_cmd[4] << 8UL) | ((Bitu)atapi_cmd[5] << 0UL);
            if (LBA >= atapi_capacity(cdrom)) {
                set_sense(0x05,0x21);
                atapi_fail();
                return;
            }
            at = cd_access(LBA,0,at);
            rb_valid = false;
            break;
        case 0x45: /* PLAY AUDIO(10): seek to the start first */
            {
                const Bitu s = ((Bitu)atapi_cmd[2] << 24UL) | ((Bitu)atapi_cmd[3] << 16UL) | ((Bitu)atapi_cmd[4] << 8UL) | ((Bitu)atapi_cmd[5] << 0UL);
                if (s != 0xFFFFFFFFul) at = cd_access(s,0,at);
            }
            break;
        case 0x47: /* PLAY AUDIO MSF: seek to the start first */
            if (!(atapi_cmd[3] == 0xFF && atapi_cmd[4] == 0xFF && atapi_cmd[5] == 0xFF)) {
                Bitu s = ((Bitu)atapi_cmd[3] * 60u + atapi_cmd[4]) * 75u + atapi_cmd[5];
                s = s >= 150u ? s - 150u : 0u;
                at = cd_access(s,0,at);
            }
            break;
        case 0x01: /* REZERO UNIT: the pickup goes to the start of the disc */
            at = cd_access(0,0,at);
            rb_valid = false;
            break;
        case 0x2F: /* VERIFY(10): the sectors are read */
            {
                const Bitu l = ((Bitu)atapi_cmd[2] << 24u) | ((Bitu)atapi_cmd[3] << 16u) | ((Bitu)atapi_cmd[4] << 8u) | atapi_cmd[5];
                const Bitu n = ((Bitu)atapi_cmd[7] << 8u) | atapi_cmd[8];
                const Bitu cap = atapi_capacity(cdrom);
                if (n != 0 && (l >= cap || l + n > cap)) {
                    set_sense(0x05,0x21);
                    atapi_fail();
                    return;
                }
                if (n != 0) at = cd_access(l,n,at);
            }
            break;
        case 0x44: /* READ HEADER: the pickup reads the sector's header */
            {
                const Bitu l = ((Bitu)atapi_cmd[2] << 24u) | ((Bitu)atapi_cmd[3] << 16u) | ((Bitu)atapi_cmd[4] << 8u) | atapi_cmd[5];
                if (l < atapi_capacity(cdrom)) at = cd_access(l,1,at);
            }
            break;
        case 0x48: /* PLAY AUDIO TRACK/INDEX */
        case 0x49: /* PLAY TRACK RELATIVE(10) */
        case 0xA5: /* PLAY AUDIO(12) */
        case 0xA9: /* PLAY TRACK RELATIVE(12) */
        case 0xBA: /* SCAN */
            {
                Bitu s = 0,e = 0;
                bool ok = true;
                if (op == 0x48) {
                    Bitu s2,e2;
                    const int st = atapi_cmd[4],et = atapi_cmd[7] < atapi_cmd[4] ? atapi_cmd[4] : atapi_cmd[7];
                    ok = atapi_track_range(cdrom,st,s,e) && atapi_track_range(cdrom,et,s2,e2);
                    if (ok) e = e2;
                    else if (atapi_track_range(cdrom,st,s,e)) {
                        /* an end track past the last track plays to the end of the disc */
                        int first,last; TMSF lo;
                        ok = cdrom->GetAudioTracks(first,last,lo) && et > last;
                        if (ok) e = atapi_msf2lba(lo);
                    }
                }
                else if (op == 0x49 || op == 0xA9) {
                    const int32_t rel = (int32_t)(((uint32_t)atapi_cmd[2] << 24u) | ((uint32_t)atapi_cmd[3] << 16u) |
                        ((uint32_t)atapi_cmd[4] << 8u) | atapi_cmd[5]);
                    const int track = (op == 0x49) ? atapi_cmd[6] : atapi_cmd[10];
                    const Bitu n = (op == 0x49) ? (((Bitu)atapi_cmd[7] << 8u) | atapi_cmd[8]) :
                        (((Bitu)atapi_cmd[6] << 24u) | ((Bitu)atapi_cmd[7] << 16u) | ((Bitu)atapi_cmd[8] << 8u) | atapi_cmd[9]);
                    Bitu ts,te;
                    ok = atapi_track_range(cdrom,track,ts,te) && (rel >= 0 || (Bitu)(-(int64_t)rel) <= ts);
                    if (ok) { s = (Bitu)((int64_t)ts + rel); e = s + n; }
                }
                else if (op == 0xA5) {
                    s = ((Bitu)atapi_cmd[2] << 24u) | ((Bitu)atapi_cmd[3] << 16u) | ((Bitu)atapi_cmd[4] << 8u) | atapi_cmd[5];
                    e = s + (((Bitu)atapi_cmd[6] << 24u) | ((Bitu)atapi_cmd[7] << 16u) | ((Bitu)atapi_cmd[8] << 8u) | atapi_cmd[9]);
                }
                else {
                    /* SCAN: from the address to the end of the disc */
                    const unsigned int type = atapi_cmd[9] >> 6u;
                    int first,last; TMSF lo;
                    if (type == 0) s = ((Bitu)atapi_cmd[2] << 24u) | ((Bitu)atapi_cmd[3] << 16u) | ((Bitu)atapi_cmd[4] << 8u) | atapi_cmd[5];
                    else if (type == 1) { TMSF m; m.min = atapi_cmd[3]; m.sec = atapi_cmd[4]; m.fr = atapi_cmd[5]; s = atapi_msf2lba(m); }
                    else if (type == 2) { Bitu te; ok = atapi_track_range(cdrom,atapi_cmd[5],s,te); }
                    else ok = false;
                    if (ok) ok = cdrom->GetAudioTracks(first,last,lo);
                    if (ok) e = atapi_msf2lba(lo);
                }
                if (!ok) {
                    set_sense(0x05,0x24); /* invalid field in CDB (track) */
                    atapi_fail();
                    return;
                }
                if (e > s && cdrom->GetSectorMode((unsigned long)s) != 0) {
                    set_sense(0x05,0x64); /* illegal mode for this track: not audio */
                    atapi_fail();
                    return;
                }
                play_start = s;
                play_len = e > s ? e - s : 0;
                if (play_len != 0) at = cd_access(s,0,at);
            }
            break;
        default:
            break;
    }

    count = 0x02;
    state = IDE_DEV_ATAPI_BUSY;
    status = IDE_STATUS_BUSY;
    schedule(at);
}

void IDEATAPICDROMDevice::data_write(Bitu v,Bitu iolen) {
    if (state == IDE_DEV_ATAPI_PACKET_COMMAND) {
        if (atapi_cmd_i < atapi_cmd_total)
            atapi_cmd[atapi_cmd_i++] = v;
        if (iolen >= 2 && atapi_cmd_i < atapi_cmd_total)
            atapi_cmd[atapi_cmd_i++] = v >> 8;
        if (iolen >= 4 && atapi_cmd_i < atapi_cmd_total) {
            atapi_cmd[atapi_cmd_i++] = v >> 16;
            atapi_cmd[atapi_cmd_i++] = v >> 24;
        }

        if (atapi_cmd_i >= atapi_cmd_total)
            atapi_cmd_completion();
    }
    else {
        if (state != IDE_DEV_DATA_WRITE) {
            LOG_MSG("ide atapi warning: data write when device not in data_write state\n");
            return;
        }
        if (!(status & IDE_STATUS_DRQ)) {
            LOG_MSG("ide atapi warning: data write with drq=0\n");
            return;
        }
        if ((sector_i+iolen) > sector_total) {
            LOG_MSG("ide atapi warning: sector already full %lu / %lu\n",(unsigned long)sector_i,(unsigned long)sector_total);
            return;
        }

        if (iolen >= 4) {
            host_writed(sector+sector_i,v);
            sector_i += 4;
        }
        else if (iolen >= 2) {
            host_writew(sector+sector_i,v);
            sector_i += 2;
        }
        else if (iolen == 1) {
            sector[sector_i++] = v;
        }

        if (sector_i >= sector_total)
            io_completion();
    }
}

Bitu IDEATADevice::data_read(Bitu iolen) {
    Bitu w = ~0u;

    if (state != IDE_DEV_DATA_READ)
        return 0xFFFFUL;

    if (!(status & IDE_STATUS_DRQ)) {
        LOG_MSG("IDE: Data read when DRQ=0\n");
        return 0xFFFFUL;
    }

    if ((sector_i+iolen) > sector_total) {
        LOG_MSG("ide ata warning: sector already read %lu / %lu\n",(unsigned long)sector_i,(unsigned long)sector_total);
        return 0xFFFFUL;
    }

    if (iolen >= 4) {
        w = host_readd(sector+sector_i);
        sector_i += 4;
    }
    else if (iolen >= 2) {
        w = host_readw(sector+sector_i);
        sector_i += 2;
    }
    /* NTS: Some MS-DOS CD-ROM drivers like OAKCDROM.SYS use byte-wide I/O for the initial identification */
    else if (iolen == 1) {
        w = sector[sector_i++];
    }

    if (sector_i >= sector_total)
        io_completion();

    return w;
}

void IDEATADevice::data_write(Bitu v,Bitu iolen) {
    if (state != IDE_DEV_DATA_WRITE) {
        LOG_MSG("ide ata warning: data write when device not in data_write state\n");
        return;
    }
    if (!(status & IDE_STATUS_DRQ)) {
        LOG_MSG("ide ata warning: data write with drq=0\n");
        return;
    }
    if ((sector_i+iolen) > sector_total) {
        LOG_MSG("ide ata warning: sector already full %lu / %lu\n",(unsigned long)sector_i,(unsigned long)sector_total);
        return;
    }

    if (iolen >= 4) {
        host_writed(sector+sector_i,v);
        sector_i += 4;
    }
    else if (iolen >= 2) {
        host_writew(sector+sector_i,v);
        sector_i += 2;
    }
    else if (iolen == 1) {
        sector[sector_i++] = v;
    }

    if (sector_i >= sector_total)
        io_completion();
}
        
void IDEATAPICDROMDevice::prepare_read(Bitu offset,Bitu size) {
    /* I/O must be WORD ALIGNED */
    assert((offset&1) == 0);
//  assert((size&1) == 0);

    sector_i = offset;
    sector_total = size;
    assert(sector_i <= sector_total);
    assert(sector_total <= sizeof(sector));
}

void IDEATAPICDROMDevice::prepare_write(Bitu offset,Bitu size) {
    /* I/O must be WORD ALIGNED */
    assert((offset&1) == 0);
//  assert((size&1) == 0);

    sector_i = offset;
    sector_total = size;
    assert(sector_i <= sector_total);
    assert(sector_total <= sizeof(sector));
}

void IDEATADevice::prepare_write(Bitu offset,Bitu size) {
    /* I/O must be WORD ALIGNED */
    assert((offset&1) == 0);
//  assert((size&1) == 0);

    sector_i = offset;
    sector_total = size;
    assert(sector_i <= sector_total);
    assert(sector_total <= sizeof(sector));
}

void IDEATADevice::prepare_read(Bitu offset,Bitu size) {
    /* I/O must be WORD ALIGNED */
    assert((offset&1) == 0);
//  assert((size&1) == 0);

    sector_i = offset;
    sector_total = size;
    assert(sector_i <= sector_total);
    assert(sector_total <= sizeof(sector));
}

void IDEATAPICDROMDevice::drop_all_cds() {
    for (auto &cd : cdrom_swaplist) {
        cd->Release();
        cd = NULL;
    }
    cdrom_swaplist.clear();
    cdrom_swaplist_pos = 0;
    if (cdrom) {
        cdrom->Release();
        cdrom = NULL;
    }
}

void IDEATAPICDROMDevice::swap_to_next_cd() {
    if (cdrom_swaplist.empty()) return;
    if (mscdex) return; // the drive manager manages swapping for us

    if (cdrom) cdrom->Release();
    cdrom = NULL;

    if (++cdrom_swaplist_pos >= cdrom_swaplist.size())
        cdrom_swaplist_pos = 0;

    (cdrom = cdrom_swaplist[cdrom_swaplist_pos])->Addref();
}

void IDEATAPICDROMDevice::generate_mmc_inquiry() {
    Bitu i;

    /* IN RESPONSE TO ATAPI COMMAND 0x12: INQUIRY */
    memset(sector,0,36);
    sector[0] = (0 << 5) | 5;   /* Peripheral qualifier=0   device type=5 (CDROM) */
    sector[1] = 0x80;       /* RMB=1 removable media */
    sector[3] = 0x21;
    if (controller->scsi != NULL) {
        sector[2] = 0x02;   /* SCSI-2 */
        sector[3] = 0x02;   /* SCSI-2 INQUIRY data format */
    }
    sector[4] = 36 - 5;     /* additional length */

    for (i=0;i < 8 && i < id_mmc_vendor_id.length();i++)
        sector[i+8] = (unsigned char)id_mmc_vendor_id[i];
    for (;i < 8;i++)
        sector[i+8] = ' ';

    for (i=0;i < 16 && i < id_mmc_product_id.length();i++)
        sector[i+16] = (unsigned char)id_mmc_product_id[i];
    for (;i < 16;i++)
        sector[i+16] = ' ';

    for (i=0;i < 4 && i < id_mmc_product_rev.length();i++)
        sector[i+32] = (unsigned char)id_mmc_product_rev[i];
    for (;i < 4;i++)
        sector[i+32] = ' ';
}

void IDEATAPICDROMDevice::generate_identify_device() {
    unsigned char csum;
    Bitu i;

    /* IN RESPONSE TO IDENTIFY DEVICE (0xA1)
       GENERATE 512-BYTE REPLY */
    memset(sector,0,512);

    host_writew(sector+(0*2),0x85C0U);  /* ATAPI device, command set #5 (what the fuck does that mean?), removable, */

    for (i=0;i < 20 && i < id_serial.length();i++)
        sector[(i^1)+(10*2)] = (unsigned char)id_serial[i];
    for (;i < 20;i++)
        sector[(i^1)+(10*2)] = ' ';

    for (i=0;i < 8 && i < id_firmware_rev.length();i++)
        sector[(i^1)+(23*2)] = (unsigned char)id_firmware_rev[i];
    for (;i < 8;i++)
        sector[(i^1)+(23*2)] = ' ';

    for (i=0;i < 40 && i < id_model.length();i++)
        sector[(i^1)+(27*2)] = (unsigned char)id_model[i];
    for (;i < 40;i++)
        sector[(i^1)+(27*2)] = ' ';

    const bool dma = has_dma();
    host_writew(sector+(49*2),
        0x0800UL|/*IORDY supported*/
        0x0400UL|/*IORDY may be disabled*/
        0x0200UL|/*LBA, must be one*/
        (dma ? 0x0100UL : 0)); /* DMA supported (with a bus master on the controller) */
    host_writew(sector+(50*2),
        0x4000UL);
    host_writew(sector+(51*2),
        0x0200UL);
    host_writew(sector+(52*2),
        dma ? 0x0200UL : 0);
    host_writew(sector+(53*2),
        0x0002UL | (dma ? 0x0004UL : 0)); /* words 64-70 (and 88) valid */
    if (dma) {
        host_writew(sector+(63*2),(uint16_t)(0x0007u | (mwdma_sel >= 0 ? (0x100u << mwdma_sel) : 0u)));
        host_writew(sector+(65*2),120);
        host_writew(sector+(66*2),120);
        host_writew(sector+(88*2),(uint16_t)(0x003Fu | (udma_sel >= 0 ? (0x100u << udma_sel) : 0u)));
    }
    host_writew(sector+(64*2),      /* PIO modes supported */
        0x0003UL);
    host_writew(sector+(67*2),      /* PIO cycle time */
        0x0078UL);
    host_writew(sector+(68*2),      /* PIO cycle time */
        0x0078UL);
    host_writew(sector+(80*2),0x01F0); /* major version number: ATA/ATAPI-4 through ATA8-ACS */
    host_writew(sector+(81*2),0x0042); /* minor version: ATA8-ACS revision 3f */
    /* command sets: word 82 bit 14 NOP, bit 9 DEVICE RESET, bit 4 PACKET, bit 3 power management.
     * words 83 and 84 bit 14 must be 1. words 85-87 say which are enabled. */
    host_writew(sector+(82*2),0x4218);
    host_writew(sector+(83*2),0x4000);
    host_writew(sector+(84*2),0x4000);
    host_writew(sector+(85*2),0x4218);
    host_writew(sector+(86*2),0x0000);
    host_writew(sector+(87*2),0x4000);
    host_writew(sector+(93*2),slave ? 0x6300 : 0x600B); /* hardware reset result, 80-conductor cable */
    host_writew(sector+(127*2),0x0001); /* Removable Media Status Notification feature set supported */
    host_writew(sector+(222*2),0x0001); /* parallel transport, ATA8-APT */
    if (controller->sata != NULL) {
        host_writew(sector+(76*2),0x0006);  /* 1.5 and 3 Gbps */
        host_writew(sector+(93*2),0x0000);
        host_writew(sector+(222*2),0x100E); /* serial transport, up to SATA 2.5 */
    }

    /* only what the ATA standard the device follows defines (packet devices are in the standard from ATA/ATAPI-4) */
    {
        const int L = ata_level();
        auto zero = [&](unsigned int a,unsigned int b) { for (unsigned int k=a;k <= b;k++) host_writew(sector+(k*2),0); };
        host_writew(sector+(80*2),L >= 4 ? (uint16_t)(ata_level_major(L) & ~0x000Eu) : 0);
        host_writew(sector+(81*2),L >= 4 ? ata_level_minor(L) : 0);
        if (dma) {
            host_writew(sector+(63*2),(uint16_t)(host_readw(sector+(63*2)) & ((ata_level_mdma(L) << 8u) | ata_level_mdma(L))));
            host_writew(sector+(88*2),(uint16_t)(host_readw(sector+(88*2)) & ((ata_level_udma(L) << 8u) | ata_level_udma(L))));
        }
        if (L < 8) zero(222,222);
        if (L < 5) zero(93,93);
        if (L < 4) { zero(82,88); zero(127,127); host_writew(sector+(53*2),(uint16_t)(host_readw(sector+(53*2)) & ~0x0004u)); }
    }

    /* integrity word (ATA/ATAPI-5 and later) */
    if (ata_level() >= 5) {
        sector[510] = 0xA5;
        csum = 0; for (i=0;i < 511;i++) csum += sector[i];
        sector[511] = 0 - csum;
    }
}

void IDEATADevice::generate_identify_device() {
    unsigned char csum;
    uint64_t total;
    Bitu i;

    /* IN RESPONSE TO IDENTIFY DEVICE (0xEC)
       GENERATE 512-BYTE REPLY */
    memset(sector,0,512);

    /* total disk capacity in sectors */
    total = sects * cyls * heads;
    if (total > LBA) total = LBA;
    const uint32_t lba28 = LBA > 0x0FFFFFFF ? 0x0FFFFFFF : (uint32_t)LBA;
    const bool dma = has_dma();
    const bool lba48 = f_lba48();

    host_writew(sector+(0*2),0x0040);   /* bit 6: 1=fixed disk (obsolete) */
    host_writew(sector+(1*2),(uint16_t)(phys_cyls > 16383 ? 16383 : phys_cyls));
    host_writew(sector+(2*2),0xC837);   /* specific configuration: no spin-up subcommand needed, data complete */
    host_writew(sector+(3*2),phys_heads);
    host_writew(sector+(4*2),phys_sects * 512); /* ATA-1: unformatted bytes per track */
    host_writew(sector+(5*2),512);      /* ATA-1: unformatted bytes per sector */
    host_writew(sector+(6*2),phys_sects);

    for (i=0;i < 20 && i < id_serial.length();i++)
        sector[(i^1)+(10*2)] = (unsigned char)id_serial[i];
    for (;i < 20;i++)
        sector[(i^1)+(10*2)] = ' ';

    host_writew(sector+(20*2),3);       /* ATA-1: dual ported multi-sector buffer with read caching */
    host_writew(sector+(21*2),0x1000);  /* ATA-1: buffer size, 512-byte units (2MB) */
    host_writew(sector+(22*2),(uint16_t)ecc_bytes); /* ATA-1..3: vendor specific bytes on READ/WRITE LONG */

    for (i=0;i < 8 && i < id_firmware_rev.length();i++)
        sector[(i^1)+(23*2)] = (unsigned char)id_firmware_rev[i];
    for (;i < 8;i++)
        sector[(i^1)+(23*2)] = ' ';

    for (i=0;i < 40 && i < id_model.length();i++)
        sector[(i^1)+(27*2)] = (unsigned char)id_model[i];
    for (;i < 40;i++)
        sector[(i^1)+(27*2)] = ' ';

    if (multiple_sector_max != 0)
        host_writew(sector+(47*2),0x8000|multiple_sector_max); /* <- READ/WRITE MULTIPLE MAX SECTORS (bits 15:8 = 80h) */

    host_writew(sector+(48*2),f_trusted() ? 0x0001 : 0x0000);  /* Trusted Computing feature set */
    host_writew(sector+(49*2),0x2000 |  /* standby timer values as specified by the standard */
                        0x0800 |        /* IORDY supported */
                        0x0400 |        /* IORDY may be disabled */
                        0x0200 |        /* LBA supported */
                        (dma ? 0x0100 : 0)); /* DMA supported (with a bus master on the controller) */
    host_writew(sector+(50*2),0x4000);
    host_writew(sector+(51*2),0x0200);  /* obsolete: PIO timing mode 2 */
    host_writew(sector+(52*2),dma ? 0x0200 : 0x0000); /* obsolete: DMA timing mode 2 */
    host_writew(sector+(53*2),0x0003 | (dma ? 0x0004 : 0)); /* words 54-58, 64-70 (and 88) valid */
    host_writew(sector+(54*2),cyls);    /* current cylinders */
    host_writew(sector+(55*2),heads);   /* current heads */
    host_writew(sector+(56*2),sects);   /* current sectors per track */
    host_writed(sector+(57*2),(uint32_t)total); /* current capacity in sectors */

    if (multiple_sector_count != 0)
        host_writew(sector+(59*2),0x0100|multiple_sector_count); /* :8  multiple sector setting is valid */
                        /* 7:0 current setting for number of log. sectors per DRQ of READ/WRITE MULTIPLE */

    host_writed(sector+(60*2),lba28);  /* total user addressable sectors (LBA) */
    if (dma) {
        host_writew(sector+(63*2),(uint16_t)((dco_mdma & 7u) | (mwdma_sel >= 0 ? (0x100u << mwdma_sel) : 0u)));
        host_writew(sector+(65*2),120); /* multiword DMA cycle times (ns) */
        host_writew(sector+(66*2),120);
    }
    host_writew(sector+(64*2),0x0003);  /* PIO modes 3 and 4 */
    host_writew(sector+(67*2),120);     /* PIO cycle time without flow control */
    host_writew(sector+(68*2),120);     /* PIO cycle time with IORDY */
    host_writew(sector+(75*2),0x0000);  /* queue depth 1 */
    host_writew(sector+(80*2),0x01FE);  /* ATA-1 through ATA8-ACS */
    host_writew(sector+(81*2),0x0042);  /* ATA8-ACS revision 3f */

    /* command sets and features supported (82-84), enabled (85-87) */
    host_writew(sector+(82*2),(uint16_t)(0x4000 | 0x2000 | 0x1000 |     /* NOP, READ BUFFER, WRITE BUFFER */
        (f_hpa() ? 0x0400 : 0) | (f_tcq() ? 0x0180 : 0) |               /* HPA, SERVICE/release interrupts */
        0x0040 | 0x0020 | 0x0008 |                                      /* look-ahead, write cache, power management */
        (f_security() ? 0x0002 : 0) | (f_smart() ? 0x0001 : 0)));
    host_writew(sector+(83*2),(uint16_t)(0x4000 | (lba48 ? 0x2400 : 0) | 0x1000 | 0x0800 | /* FLUSH CACHE (EXT), 48-bit, DCO */
        (f_aam() ? 0x0200 : 0) | (f_hpa() ? 0x0100 : 0) |                /* AAM, SET MAX security extension */
        (f_puis() ? 0x0020 : 0) | 0x0008 | (f_tcq() ? 0x0002 : 0) | 0x0001)); /* PUIS, APM, TCQ, DOWNLOAD MICROCODE */
    const uint16_t w84 = (uint16_t)(0x4000 | 0x2000 |                    /* IDLE IMMEDIATE with UNLOAD */
        ((f_tcq() && f_fua()) ? 0x0080 : 0) | (f_fua() ? 0x0040 : 0) | 0x0020 | /* FUA commands, GPL */
        (f_stream() ? 0x0010 : 0) | ((f_smart() && f_selftest()) ? 0x0002 : 0) | ((f_smart() && f_errlog()) ? 0x0001 : 0));
    host_writew(sector+(84*2),w84);
    host_writew(sector+(85*2),(uint16_t)(0x4000 | 0x2000 | 0x1000 |
        ((f_hpa() && LBA < native_LBA) ? 0x0400 : 0) | (serv_irq_en ? 0x0100 : 0) | (rel_irq_en ? 0x0080 : 0) |
        (read_lookahead ? 0x0040 : 0) | (write_cache_on() ? 0x0020 : 0) | 0x0008 |
        (sec_enabled ? 0x0002 : 0) | ((f_smart() && smart_enabled) ? 0x0001 : 0)));
    host_writew(sector+(86*2),(uint16_t)(0x8000 | (lba48 ? 0x2400 : 0) | 0x1000 | 0x0800 |
        (aam_enabled ? 0x0200 : 0) | (setmax_state != SM_INACTIVE ? 0x0100 : 0) |
        (puis_enabled ? 0x0020 : 0) | (apm_enabled ? 0x0008 : 0) | (f_tcq() ? 0x0002 : 0) | 0x0001));
    host_writew(sector+(87*2),(uint16_t)(0x4000 | (w84 & 0x20E3)));
    if (dma) host_writew(sector+(88*2),(uint16_t)((dco_udma & 0x3Fu) | (udma_sel >= 0 ? (0x100u << udma_sel) : 0u)));
    if (f_security()) {
        const double m = erase_time_ms(false) / 120000.0,me = erase_time_ms(true) / 120000.0;
        host_writew(sector+(89*2),(uint16_t)(m >= 254.0 ? 255 : m + 1.0));  /* security erase time, 2 minute units */
        host_writew(sector+(90*2),(uint16_t)(me >= 254.0 ? 255 : me + 1.0));
        host_writew(sector+(92*2),sec_master_id);
    }
    host_writew(sector+(91*2),apm_enabled ? apm_level : 0);
    /* hardware reset result: device 0 passed diagnostics (number by jumper), device 1 likewise; 80-conductor cable */
    host_writew(sector+(93*2),slave ? 0x6300 : 0x600B);
    if (f_aam()) host_writew(sector+(94*2),(uint16_t)(0x8000u | (aam_enabled ? aam_level : 0u)));
    if (f_stream()) {
        const double ms_per_sector = sector_ms > 0 ? sector_ms : 0.01;
        double t = ms_per_sector * 65536.0; /* granularity 1000us = 1ms */
        host_writew(sector+(95*2),8);       /* stream minimum request size */
        host_writew(sector+(96*2),(uint16_t)(t > 65535.0 ? 65535.0 : t));
        t = (IDE_HD_FULL_STROKE_MS / 2.0 + rev_ms / 2.0) * 256.0;
        host_writew(sector+(97*2),(uint16_t)(t > 65535.0 ? 65535.0 : t));
        host_writed(sector+(98*2),1000);    /* streaming performance granularity: 1000 microseconds */
        t = (ms_per_sector + 0.05) * 65536.0;
        host_writew(sector+(104*2),(uint16_t)(t > 65535.0 ? 65535.0 : t));
    }
    if (lba48) {
        host_writed(sector+(100*2),(uint32_t)(LBA & 0xFFFFFFFF)); // 48bit LBA lower 32 bits
        host_writed(sector+(102*2),(uint32_t)(LBA >> 32));        // 48bit LBA upper 32 bits
    }
    host_writew(sector+(106*2),0x4000); /* one 512-byte logical sector per physical sector */
    host_writew(sector+(119*2),(uint16_t)(0x4000 | 0x0010 | (dma ? 0x0008 : 0) | (f_wunc() ? 0x0004 : 0) | (f_wrv() ? 0x0002 : 0)));
    host_writew(sector+(120*2),(uint16_t)(0x4000 | 0x0010 | (dma ? 0x0008 : 0) | (f_wunc() ? 0x0004 : 0) |
        ((f_wrv() && wrv_enabled) ? 0x0002 : 0)));
    if (f_security())
        host_writew(sector+(128*2),(uint16_t)(0x0001 | (sec_enabled ? 0x0002 : 0) | (sec_locked ? 0x0004 : 0) |
            (sec_frozen ? 0x0008 : 0) | (sec_attempts == 0 ? 0x0010 : 0) | 0x0020 | (sec_maxlevel ? 0x0100 : 0)));
    host_writew(sector+(206*2),0x003F); /* SCT Command Transport: long sector access, write same, ERC, features, tables */
    if (f_wrv()) {
        host_writed(sector+(210*2),(uint32_t)wrv_sectors);
        host_writed(sector+(212*2),8192);
        host_writew(sector+(220*2),wrv_mode);
    }
    if (f_nvcache() || f_nvpm()) {
        host_writew(sector+(214*2),(uint16_t)(0x1100 | (f_nvcache() ? 0x0010 : 0) | (f_nvpm() ? 0x0001 : 0)));
        host_writed(sector+(215*2),(uint32_t)nvc_size);
        host_writew(sector+(217*2),50);     /* NV cache read speed, MB/s */
        host_writew(sector+(218*2),30);     /* NV cache write speed, MB/s */
        host_writew(sector+(219*2),(uint16_t)((spinup_ms + 999.0) / 1000.0)); /* estimated spin-up time, seconds */
    }
    host_writew(sector+(222*2),0x0001); /* parallel transport, ATA8-APT */
    if (controller->sata != NULL) {
        host_writew(sector+(75*2),f_ncq() ? 31 : 0);                /* 32 queued commands */
        host_writew(sector+(76*2),(uint16_t)(0x0006 | (f_ncq() ? 0x0100 : 0))); /* 1.5 and 3 Gbps, NCQ */
        host_writew(sector+(93*2),0x0000);
        host_writew(sector+(222*2),0x100E); /* serial transport, up to SATA 2.5 */
    }
    host_writew(sector+(234*2),1);      /* DOWNLOAD MICROCODE mode 3: 1 to 128 blocks per command */
    host_writew(sector+(235*2),128);

    /* only what the ATA standard the device follows defines */
    {
        const int L = ata_level();
        auto zero = [&](unsigned int a,unsigned int b) { for (unsigned int k=a;k <= b;k++) host_writew(sector+(k*2),0); };
        host_writew(sector+(80*2),ata_level_major(L));
        host_writew(sector+(81*2),ata_level_minor(L));
        if (dma) {
            host_writew(sector+(63*2),(uint16_t)(host_readw(sector+(63*2)) & ((ata_level_mdma(L) << 8u) | ata_level_mdma(L))));
            host_writew(sector+(88*2),(uint16_t)(host_readw(sector+(88*2)) & ((ata_level_udma(L) << 8u) | ata_level_udma(L))));
        }
        if (L < 8) { zero(119,120); zero(206,213); zero(220,220); zero(222,223); zero(234,235); }
        if (L < 7) { zero(106,106); }
        if (L < 6) { zero(92,92); }
        if (L < 5) { zero(2,2); zero(93,93); }
        if (L < 4) {
            /* ATA-3: words 82 and 83 only report SMART, security, removable media and power management */
            zero(84,91); zero(75,75);
            host_writew(sector+(82*2),(uint16_t)(host_readw(sector+(82*2)) & 0x000Bu));
            host_writew(sector+(83*2),0x4000);
            host_writew(sector+(53*2),(uint16_t)(host_readw(sector+(53*2)) & ~0x0004u));
        }
        if (L < 3) { zero(80,83); zero(128,128); host_writew(sector+(49*2),(uint16_t)(host_readw(sector+(49*2)) & ~0x2000u)); }
        if (L < 2) {
            /* ATA-1: no PIO mode or IORDY reporting (words 64-70, word 53 bit 1) */
            zero(64,70);
            host_writew(sector+(53*2),(uint16_t)(host_readw(sector+(53*2)) & 0x0001u));
            host_writew(sector+(49*2),(uint16_t)(host_readw(sector+(49*2)) & 0x0300u));
        }
    }

    /* integrity word (ATA/ATAPI-5 and later) */
    if (ata_level() >= 5) {
        sector[510] = 0xA5;
        csum = 0; for (i=0;i < 511;i++) csum += sector[i];
        sector[511] = 0 - csum;
    }
}

IDEATADevice::IDEATADevice(IDEController *c,unsigned char disk_index,bool _slave)
    : IDEDevice(c,_slave), id_serial(drive_serial("8086",c->interface_index,_slave,0/*primary master*/)),
      id_firmware_rev("8086"), id_model("DOSBox-X IDE disk"), bios_disk_index(disk_index) {
    sector_i = sector_total = 0;

    type = IDE_TYPE_HDD;
    /* As real drives report, not all that fits in the buffer: a guest OS without bus master DMA moves a
     * whole block in its interrupt handler. With 128 sectors that took Windows 2000 20 to 35 ms, in which
     * its sound mixer could not run and playback had gaps (KVM core). */
    multiple_sector_max = 16;
    multiple_sector_count = 1;
    geo_translate = false;
    heads = 0;
    sects = 0;
    cyls = 0;
    progress_count = 0;
    phys_heads = 0;
    phys_sects = 0;
    phys_cyls = 0;

    /* power-on: timestamps, power-on hours and the temperature history start now */
    poweron_time = PIC_FullIndex();
    temp_t = temp_hist_t = poweron_time;
    for (auto &h : temp_hist) h = (int8_t)0x80;
    temp_hist[0] = 25;
    host_writew(selective_log,0x0001);
}

IDEATADevice::~IDEATADevice() {
}

imageDisk *IDEATADevice::getBIOSdisk() {
    if (bios_disk_index >= (2 + MAX_HDD_IMAGES)) return NULL;
    return imageDiskList[bios_disk_index];
}

CDROM_Interface *IDEATAPICDROMDevice::getMSCDEXDrive() {
    return cdrom;
}

void IDEATADevice::update_from_biosdisk() {
	imageDisk *dsk = getBIOSdisk();
	if (dsk == NULL) {
		LOG_MSG("WARNING: IDE update from BIOS disk failed, disk not available\n");
		return;
	}

	geo_translate = false;
	cyls = dsk->cylinders;
	heads = dsk->heads;
	sects = dsk->sectors;
    LBA = dsk->getLBA();
    factory_LBA = LBA;
    native_LBA = (dco_maxlba != 0 && dco_maxlba < factory_LBA) ? dco_maxlba + 1u : factory_LBA;
    if (hpa_nv_max != 0 && hpa_nv_max < native_LBA) LBA = hpa_nv_max;
    else LBA = native_LBA;

	if (heads > 16) {
		geo_translate = true;

		/* One additional correction: The disk image is probably using BIOS-style geometry
		   translation (such as C/H/S 1024/64/63) which is impossible given that the IDE
		   standard only allows up to 16 heads. So we have to translate the geometry. */

		/* If we can't divide the heads down, then pick a LBA-like mapping that is good enough.
		 * Note that if what we pick does not evenly map to the INT 13h geometry, and the partition
		 * contained within is not an LBA type FAT16/FAT32 partition, then Windows 95's IDE driver
		 * will ignore this device and fall back to using INT 13h. For user convenience we will
		 * print a warning to reminder the user of exactly that. */
        if(LBA <= 17ULL * 1024ULL * 4ULL) {
            sects = 17;
            heads = 4;
        }
        else if(LBA <= 17ULL * 1024ULL * 8ULL) {
            sects = 17;
            heads = 8;
        }
        else if(LBA <= 32ULL * 1024ULL * 16ULL) {
            sects = 32;
            heads = 16;
        }
        else if(LBA > 63ULL * 1024ULL * 255ULL && LBA > 65535ULL * 16ULL * 63ULL) { // Over 8.4GB, use max CHS values
            sects = 255;
            heads = 16;
        }
        else {
            sects = 63;  // Up to 8.4GB
            heads = 16;
        }


    	cyls = (uint32_t)(LBA / (sects * heads));
        if(cyls >= 65535UL) cyls = 65535; // max cyls for IDE CHS is 65535

	}
    LOG_MSG("IDE: Disk size: %gMB, BIOS C/H/S: %u/%u/%u, IDE: %u/%u/%u\n",
        (double)LBA * 512.0 / (1024.0 * 1024.0),
        (unsigned int)dsk->cylinders,
        (unsigned int)dsk->heads,
        (unsigned int)dsk->sectors,
        (unsigned int)cyls,
        (unsigned int)heads,
        (unsigned int)sects);

	phys_heads = heads;
	phys_sects = sects;
	phys_cyls = cyls;

	mech_init();
}

void IDE_Auto(signed char &index,bool &slave) {
    unsigned int i;

    index = -1;
    slave = false;
    for (i=0;i < MAX_IDE_CONTROLLERS;i++) {
        IDEController* c;
        if((c = idecontroller[i]) == NULL) continue;
        index = (signed char)i;

        if (c->device[0] == NULL) {
            slave = false;
            break;
        }
        if (c->device[1] == NULL) {
            slave = true;
            break;
        }
    }
}

bool IDE_controller_occupied(signed char index, bool slave) { // Return true if specified slot is occupied 
    if(idecontroller[index] == NULL) return false;
    const uint8_t ide_device = slave ? 1 : 0;
    if(idecontroller[index]->device[ide_device] == NULL) {
        return false;
    }
    else {
        return true;
    }
}

/* the user changed the disc (DOSBox-X swap/mount): the drive goes through removal and insertion */
static void IDE_ATAPI_MediaChanged(IDEATAPICDROMDevice *atapi,unsigned int pk,bool immediate) {
	bool empty = false;

	if (atapi->cdrom == NULL || atapi->cdrom->class_id == CDROM_Interface::ID_FAKE) {
		if (atapi->cdrom == NULL) empty = true;
		else {
			CDROM_Interface_Fake *fake = (CDROM_Interface_Fake*)(atapi->cdrom);
			if (fake->isEmpty) empty = true;
		}
	}

	/* a guest that locked the tray would not have let the disc out. The change is made anyway,
	 * the guest sees it as if the user pressed the eject button and then changed the disc. */
	if (atapi->locked) {
		LOG_MSG("IDE ATAPI: the disc was changed while the guest had the tray locked\n");
		atapi->post_media_event(0x01/*EjectRequest*/);
		if (!empty) atapi->swapped_locked_at = PIC_FullIndex(); /* see start_stop_unit() */
	}
	atapi->post_media_event(0x03/*MediaRemoval*/);
	atapi->tray_open = false;
	atapi->rb_valid = false;

	/* the guest learns of the change through UNIT ATTENTION (and media events) */
	atapi->has_changed = true;

	PIC_RemoveSpecificEvents(IDE_ATAPI_SpinDown,pk);
	PIC_RemoveSpecificEvents(IDE_ATAPI_SpinUpComplete,pk);
	PIC_RemoveSpecificEvents(IDE_ATAPI_CDInsertion,pk);

	if (empty) {
		/* no disc: medium not present */
		atapi->loading_mode = LOAD_READY;
	}
	else if (immediate) {
		/* the new disc is ready right away */
		atapi->loading_mode = LOAD_DISC_READIED;
		atapi->post_media_event(0x02/*NewMedia*/);
		PIC_AddEvent(IDE_ATAPI_SpinDown,atapi->spindown_timeout/*ms*/,pk);
	}
	else {
		atapi->loading_mode = LOAD_INSERT_CD;
		PIC_AddEvent(IDE_ATAPI_CDInsertion,atapi->cd_insertion_time/*ms*/,pk);
	}
}

void IDE_ATAPI_MediaChangeNotify(signed char index, bool slave, bool immediate) {
	IDEController *c;
	IDEDevice *dev;

	if (index < 0 || index >= MAX_DRIVE_CONTROLLERS)
		return;

	c = idecontroller[index];
	if (c == NULL)
		return;

	dev = c->device[slave?1:0];
	if (dev == NULL)
		return;

	if (dev->type == IDE_TYPE_CDROM) {
		IDEATAPICDROMDevice *atapi = (IDEATAPICDROMDevice*)dev;
		const unsigned int pk = IDEEventPack(index,slave).get();

		LOG_MSG("IDE ATAPI acknowledge media change\n");
		if (immediate) LOG_MSG("--media change is immediate");

		atapi->swap_to_next_cd();
		IDE_ATAPI_MediaChanged(atapi,pk,immediate);
	}

	DOS_EnableDriveIDEMenu((unsigned char)index,slave);
}

void IDE_ATAPI_MediaChangeNotifyAll(bool immediate) {
	for (unsigned int ide=0;ide < MAX_DRIVE_CONTROLLERS;ide++) {
		for (unsigned int ms=0;ms < 2;ms++) {
			IDE_ATAPI_MediaChangeNotify(ide,ms,immediate);
		}
	}
}

/* drive_index = drive letter 0...A to 25...Z */
void IDE_ATAPI_MediaChangeNotify(unsigned char drive_index,bool immediate) {
	for (unsigned int ide=0;ide < MAX_DRIVE_CONTROLLERS;ide++) {
		IDEController *c = idecontroller[ide];
		if (c == NULL) continue;
		for (unsigned int ms=0;ms < 2;ms++) {
			const unsigned int pk = IDEEventPack(c->interface_index,ms).get();
			IDEDevice *dev = c->device[ms];
			if (dev == NULL) continue;
			if (dev->type == IDE_TYPE_CDROM) {
				IDEATAPICDROMDevice *atapi = (IDEATAPICDROMDevice*)dev;
				if (drive_index == atapi->drive_index) {
					LOG_MSG("IDE ATAPI acknowledge media change for drive %c\n",drive_index+'A');
					if (immediate) LOG_MSG("--media change is immediate");

					CDROM_Interface *cdrom = NULL;

					if (atapi->mscdex) {
						if (GetMSCDEXDrive(drive_index,&cdrom)) {
							if (atapi->cdrom) atapi->cdrom->Release();
							(atapi->cdrom = cdrom)->Addref();
						}
					}

					IDE_ATAPI_MediaChanged(atapi,pk,immediate);
				}
			}
		}
	}
}

int CDROM_AllocateInterface(const char* physicalPath,int forceCD,uint16_t numDrive,CDROM_Interface **cdrom);

bool IDE_CDROM_Eject(int index,bool slave) {
	IDEATAPICDROMDevice *dev;
	IDEController *c;

	if (index < 0 || index >= MAX_DRIVE_CONTROLLERS)
		return false;

	c = idecontroller[index];
	if(c == NULL)
		return false;

	if (c->device[slave?1:0] == NULL)
		return false;

	dev = dynamic_cast<IDEATAPICDROMDevice*>(c->device[slave]);
	if (!dev)
		return false;

        CDROM_Interface *cdrom = NULL;
        if (CDROM_AllocateInterface("empty",true,0xFFFF/*invalid subunit*/,&cdrom))/*Addrefs*/
                return false;

        dev->drop_all_cds();
        (dev->cdrom = cdrom)->Addref();
        cdrom->Release();

        return true;
}

/* the disc in the drive is another one, or there is none */
static void IDE_CDROM_DiscReplaced(IDEATAPICDROMDevice *dev,signed char index,bool slave) {
	IDE_ATAPI_MediaChanged(dev,IDEEventPack(index,slave).get(),/*immediate*/!dos_kernel_disabled);
}

bool IDE_CDROM_RemoveDisc(signed char index,bool slave) {
	if (!IDE_is_CDROM(index,slave)) return false;

	IDEATAPICDROMDevice *dev = static_cast<IDEATAPICDROMDevice*>(idecontroller[index]->device[slave?1:0]);
	if (!IDE_CDROM_Eject(index,slave)) return false;
	IDE_CDROM_DiscReplaced(dev,index,slave);
	return true;
}

static void IDE_BM_BiosSetupDrive(unsigned int ch,unsigned int drv);

bool IDE_CDROM_Attach(signed char index,bool slave,const std::vector<CDROM_Interface*> &cds,bool opt_replace) {
	IDEATAPICDROMDevice *dev;
	IDEController *c;
	bool replaced = false;

	if (index < 0 || index >= MAX_DRIVE_CONTROLLERS)
		return false;
	if (cds.empty())
		return false;

	c = idecontroller[index];
	if(c == NULL) {
		LOG_MSG("IDE: WARNING: %s controller not available. Check setting or specify another controller.", drive_place(index,slave).c_str());
		return false;
	}

	if (opt_replace && c->device[slave?1:0] != NULL) {
		dev = dynamic_cast<IDEATAPICDROMDevice*>(c->device[slave?1:0]);
		if(dev == NULL) {
			LOG_MSG("IDE: Unable to attach CD-ROM images");
			return false;
		}

		dev->drop_all_cds();
		(dev->cdrom = cds[0])->Addref();
		replaced = true;
	}
	else {
		if (c->device[slave?1:0] != NULL) {
			LOG_MSG("IDE: WARNING: %s already occupied, specify another slot.",drive_place(index,slave).c_str());
			return false;
		}

		dev = new IDEATAPICDROMDevice(c,0xFFu/*no drive*/,slave,cds[0]);
		if(dev == NULL) {
			LOG_MSG("IDE: Unable to attach CD-ROM images");
			return false;
		}
	}

	if (cds.size() > 1) {
		assert(dev->cdrom_swaplist.empty());
		assert(dev->cdrom_swaplist_pos == 0);
		for (auto &cd : cds) {
			cd->Addref();
			dev->cdrom_swaplist.push_back(cd);
		}
	}

	c->device[slave?1:0] = (IDEDevice*)dev;
	if (replaced) IDE_CDROM_DiscReplaced(dev,index,slave);	/* another disc in the same drive */
	else c->drive_changed();
	LOG_MSG("IMGMOUNT: CD-ROM image mounted to (%s)", drive_place(index,slave).c_str());
	if (index <= 1) IDE_BM_BiosSetupDrive((unsigned int)index,slave ? 1u : 0u);
	DOS_EnableDriveIDEMenu((unsigned char)index,slave);
	return true;
}

struct ide_opt_spec_t {
	signed char index = -1;
	bool slave = false;
};

bool IDE_CDROM_ParseOptSpec(struct ide_opt_spec_t &spec,const std::string &opts) {
	const char *opts_c = opts.c_str();

	/* opts: "1m" "1s" "2m" "2s" etc */
	if (isdigit(*opts_c)) {
		const unsigned int c = strtoul(opts_c,(char**)(&opts_c),10);
		if (c <= 128) spec.index = (signed char)(c - 1u);

		if (*opts_c == 'm') {
			spec.slave = false;
			opts_c++;
		}
		else if (*opts_c == 's') {
			spec.slave = true;
			opts_c++;
		}
	}

	return true;
}

bool IDE_CDROM_Attach(const std::string &opts,const std::vector<CDROM_Interface*> &cds,bool opt_replace) {
	struct ide_opt_spec_t spec;

	if (!IDE_CDROM_ParseOptSpec(spec,opts)) return false;
	return IDE_CDROM_Attach(spec.index,spec.slave,cds,opt_replace);
}

bool IDE_CDROM_Detach(signed char index,bool slave) {
	IDEATAPICDROMDevice *dev;
	IDEController *c;

	if (index < 0 || index >= MAX_DRIVE_CONTROLLERS)
		return false;

	c = idecontroller[index];
	if(c == NULL)
		return false;

	if (c->device[slave?1:0] == NULL)
		return false;

	dev = dynamic_cast<IDEATAPICDROMDevice*>(c->device[slave]);
	if (dev) {
		delete dev;
		c->device[slave] = NULL;
		c->drive_changed();
	}

	DOS_EnableDriveIDEMenu((unsigned char)index,slave);
	return true;
}

bool IDE_CDROM_Detach(const std::string &opts) {
	struct ide_opt_spec_t spec;

	if (!IDE_CDROM_ParseOptSpec(spec,opts)) return false;
	return IDE_CDROM_Detach(spec.index,spec.slave);
}

bool IDE_is_CDROM(signed char index,bool slave) {
	IDEATAPICDROMDevice *dev;
	IDEController *c;

	if (index < 0 || index >= MAX_DRIVE_CONTROLLERS)
		return false;

	c = idecontroller[index];
	if(c == NULL)
		return false;

	if (c->device[slave?1:0] == NULL)
		return false;

	dev = dynamic_cast<IDEATAPICDROMDevice*>(c->device[slave]);
	if (dev) return true;

	return false;
}

bool IDE_is_CDROM(const std::string &opts) {
	struct ide_opt_spec_t spec;

	if (!IDE_CDROM_ParseOptSpec(spec,opts)) return false;
	return IDE_is_CDROM(spec.index,spec.slave);
}

/* drive_index = drive letter 0...A to 25...Z */
void IDE_CDROM_Attach(signed char index,bool slave,unsigned char drive_index) {
    IDEController *c;
    IDEATAPICDROMDevice *dev;

    if (index < 0 || index >= MAX_DRIVE_CONTROLLERS) return;
    c = idecontroller[index];
    if(c == NULL) {
        LOG_MSG("IDE: WARNING: %s controller not available. Check setting or specify another controller.", drive_place(index,slave).c_str());
        return;
    }

    if (c->device[slave?1:0] != NULL) {
        LOG_MSG("IDE: WARNING: %s already occupied, specify another slot.",drive_place(index,slave).c_str());
        return;
    }

    CDROM_Interface *cdrom = NULL;

    if (!GetMSCDEXDrive(drive_index,&cdrom)) {
        LOG_MSG("IDE: Asked to attach CD-ROM that does not exist\n");
        return;
    }

    dev = new IDEATAPICDROMDevice(c,drive_index,slave,cdrom);
    if(dev == NULL) {
        LOG_MSG("IMGMOUNT: Failed to allocate CD-ROM drive %c to %s", drive_index + 'A', drive_place(index,slave).c_str());
        return;
    }
    dev->mscdex = true; /* mark that the cdrom object is attached to MSCDEX emulation */
    cdrom->Release();
    c->device[slave?1:0] = (IDEDevice*)dev;
    c->drive_changed();
    LOG_MSG("IMGMOUNT: CD-ROM image mounted to drive %c (%s)", drive_index + 'A', drive_place(index,slave).c_str());
    if (index <= 1) IDE_BM_BiosSetupDrive((unsigned int)index,slave ? 1u : 0u);
}

/* drive_index = drive letter 0...A to 25...Z */
void IDE_CDROM_Detach(unsigned char drive_index) {
    for (int index = 0; index < MAX_DRIVE_CONTROLLERS; index++) {
        IDEController *c = idecontroller[index];
        if (c)
        for (int slave = 0; slave < 2; slave++) {
            IDEATAPICDROMDevice *dev;
            dev = dynamic_cast<IDEATAPICDROMDevice*>(c->device[slave]);
            if (dev && dev->drive_index == drive_index) {
                delete dev;
                c->device[slave] = NULL;
                c->drive_changed();
            }
        }
    }
}

void IDE_CDROM_Detach_Ret(signed char &indexret,bool &slaveret,unsigned char drive_index) {
    indexret = -1;
    for (int index = 0; index < MAX_DRIVE_CONTROLLERS; index++) {
        IDEController *c = idecontroller[index];
        if (c)
        for (int slave = 0; slave < 2; slave++) {
            IDEATAPICDROMDevice *dev;
            dev = dynamic_cast<IDEATAPICDROMDevice*>(c->device[slave]);
            if (dev && dev->drive_index == drive_index) {
                delete dev;
                c->device[slave] = NULL;
                c->drive_changed();
                slaveret = slave;
                indexret = index;
            }
        }
    }
}

void IDE_CDROM_DetachAll() {
    for (int index = 0; index < MAX_DRIVE_CONTROLLERS; index++) {
        IDEController *c = idecontroller[index];
        if (c)
        for (int slave = 0; slave < 2; slave++) {
            IDEATAPICDROMDevice *dev;
            dev = dynamic_cast<IDEATAPICDROMDevice*>(c->device[slave]);
            if (dev) {
                delete dev;
                c->device[slave] = NULL;
                c->drive_changed();
            }
        }
    }
    DOS_EnableDriveIDEMenuAll();
}

/* bios_disk_index = index into BIOS INT 13h disk array: imageDisk *imageDiskList[MAX_DISK_IMAGES]; */
void IDE_Hard_Disk_Attach(signed char index,bool slave,unsigned char bios_disk_index/*not INT13h, the index into DOSBox-X's BIOS drive emulation*/) {
    IDEController *c;
    IDEATADevice *dev;

    if (index < 0 || index >= MAX_DRIVE_CONTROLLERS) return;
    c = idecontroller[index];
    if(c == NULL) {
        LOG_MSG("IDE: WARNING: %s controller not available. Check setting or specify another controller.", drive_place(index,slave).c_str());
        return;
    }

    if (c->device[slave?1:0] != NULL) {
        LOG_MSG("IDE: WARNING: %s already occupied, specify another slot.", drive_place(index,slave).c_str());
        return;
    }

    if (imageDiskList[bios_disk_index] == NULL) {
        LOG_MSG("IDE: Asked to attach bios disk that does not exist\n");
        return;
    }

    if (c->scsi != NULL) {
        if (imageDiskList[bios_disk_index]->getSectSize() != 512) {
            LOG_MSG("SCSI: only hard disk images with 512 bytes per sector can be attached");
            return;
        }
        dev = new SCSIDiskDevice(c,bios_disk_index,slave);
    }
    else dev = new IDEATADevice(c,bios_disk_index,slave);
    dev->update_from_biosdisk();
    c->device[slave?1:0] = (IDEDevice*)dev;
    c->drive_changed();
    LOG_MSG("IMGMOUNT: HDD image mounted to drive no. %d (%s)", bios_disk_index, drive_place(index,slave).c_str());
    if (index <= 1) IDE_BM_BiosSetupDrive((unsigned int)index,slave ? 1u : 0u);
}

/* where the disk is attached (as IDE_Hard_Disk_Attach takes it), false if it is on no controller */
bool IDE_Hard_Disk_Place(unsigned char bios_disk_index,signed char &index,bool &slave) {
    for (int i = 0; i < MAX_DRIVE_CONTROLLERS; i++) {
        if (idecontroller[i] == NULL) continue;
        for (int d = 0; d < 2; d++) {
            const IDEATADevice *dev = dynamic_cast<IDEATADevice*>(idecontroller[i]->device[d]);
            if (dev != NULL && dev->bios_disk_index == bios_disk_index) {
                index = (signed char)i;
                slave = d != 0;
                return true;
            }
        }
    }
    return false;
}

/* bios_disk_index = index into BIOS INT 13h disk array: imageDisk *imageDiskList[MAX_DISK_IMAGES]; */
void IDE_Hard_Disk_Detach(unsigned char bios_disk_index) {
    for (int index = 0; index < MAX_DRIVE_CONTROLLERS; index++) {
        IDEController *c = idecontroller[index];
        if (c)
        for (int slave = 0; slave < 2; slave++) {
            IDEATADevice *dev;
            dev = dynamic_cast<IDEATADevice*>(c->device[slave]);
            if (dev && dev->bios_disk_index == bios_disk_index) {
                delete dev;
                c->device[slave] = NULL;
                c->drive_changed();
            }
        }
    }
}


std::string GetIDEPosition(unsigned char bios_disk_index) {
    std::string idepos;
    for (int index = 0; index < MAX_DRIVE_CONTROLLERS; index++) {
        IDEController *c = GetIDEController(index);
        if (c)
        for (int slave = 0; slave < 2; slave++) {
            IDEATADevice *dev = dynamic_cast<IDEATADevice*>(c->device[slave]);
            if (dev && dev->bios_disk_index == bios_disk_index) {
                if (index >= MAX_IDE_CONTROLLERS) return drive_place(index,slave != 0);
                idepos = std::to_string(index + 1) + (slave ? 's' : 'm');
                return idepos;
            }
        }
    }
    idepos = "n/a";
    return idepos;
}

std::string GetIDEInfo() {
    std::string info;
    for (int index = 0; index < MAX_DRIVE_CONTROLLERS; index++) {
        IDEController *c = GetIDEController(index);
        if (c)
        for (int slave = 0; slave < 2; slave++) {
            //IDEATADevice *dev = dynamic_cast<IDEATADevice*>(c->device[slave]); UNUSED
            if (index >= MAX_IDE_CONTROLLERS) {
                if (c->device[slave] == NULL) continue;
                info+=drive_place(index,slave!=0)+": ";
            }
            else info+="IDE position "+std::to_string(index+1)+(slave?'s':'m')+": ";
            if (dynamic_cast<IDEATADevice*>(c->device[slave])) info+="disk image";
            else if (dynamic_cast<IDEATAPICDROMDevice*>(c->device[slave])) info+="CD image";
            else info+="none";
            info+="\n";
        }
    }
    return info;
}

void Get_IDECD_drives(std::vector<int> &v) {
    for (int index = 0; index < MAX_DRIVE_CONTROLLERS; index++) {
        IDEController *c = GetIDEController(index);
        if (c) for (int slave = 0; slave < 2; slave++) {
            IDEATAPICDROMDevice* d = dynamic_cast<IDEATAPICDROMDevice*>(c->device[slave]);
            if (d) v.push_back(d->drive_index);
        }
    }
}

static IDEController* GetIDEController(Bitu idx) {
    if (idx >= MAX_DRIVE_CONTROLLERS) return NULL;
    return idecontroller[idx];
}

bool isIDEControllerPresent(int8_t idx) {
    return (idecontroller[idx] != NULL);
}

static bool IDE_CPU_Is_Vm86() {
    return (cpu.pmode && ((GETFLAG_IOPL<cpu.cpl) || GETFLAG(VM)));
}

static void ide_baseio_w(Bitu port,Bitu val,Bitu iolen);

static Bitu IDE_SelfIO_In(IDEController *ide,Bitu port,Bitu len) {
    if (ide->int13fakev86io && IDE_CPU_Is_Vm86()) {
        /* Trigger I/O in virtual 8086 mode, where the OS can trap it and act on it.
         * Windows 95 uses V86 traps to help "autodetect" what IDE drive and port the
         * BIOS uses on INT 13h so that its internal IDE driver can take over, which
         * is the whole reason for this hack. */
        return CPU_ForceV86FakeIO_In(port,len);
    }
    else {
        return ide_baseio_r(port,len);
    }
}

static void IDE_SelfIO_Out(IDEController *ide,Bitu port,Bitu val,Bitu len) {
    if (ide->int13fakev86io && IDE_CPU_Is_Vm86()) {
        /* Trigger I/O in virtual 8086 mode, where the OS can trap it and act on it.
         * Windows 95 uses V86 traps to help "autodetect" what IDE drive and port the
         * BIOS uses on INT 13h so that it's internal IDE driver can take over, which
         * is the whole reason for this hack. */
        CPU_ForceV86FakeIO_Out(port,val,len);
    }
    else {
        ide_baseio_w(port,val,len);
    }
}

/* The fake BIOS sector read of IDE_EmuINT13DiskReadByBIOS*(): the port accesses a BIOS makes to
 * read one sector, each a round trip into the guest, where the OS can trap it. The data is read
 * and discarded. */
static void IDE_FakeV86SectorReadPorts(IDEController *ide,uint8_t drivehead,uint8_t r3,uint8_t r4,uint8_t r5) {
    IDE_SelfIO_In(ide,ide->base_io+7u,1);        /* dum de dum reading status */
    IDE_SelfIO_Out(ide,ide->base_io+6u,drivehead,1); /* drive and head */
    IDE_SelfIO_In(ide,ide->base_io+7u,1);        /* dum de dum reading status */
    IDE_SelfIO_Out(ide,ide->base_io+2u,0x01,1);  /* sector count */
    IDE_SelfIO_Out(ide,ide->base_io+3u,r3,1);    /* sector number (LBA bits 0-7) */
    IDE_SelfIO_Out(ide,ide->base_io+4u,r4,1);    /* cylinder lo (LBA bits 8-15) */
    IDE_SelfIO_Out(ide,ide->base_io+5u,r5,1);    /* cylinder hi (LBA bits 16-23) */
    IDE_SelfIO_Out(ide,ide->base_io+6u,drivehead,1); /* drive and head */
    IDE_SelfIO_In(ide,ide->base_io+7u,1);        /* dum de dum reading status */
    IDE_SelfIO_Out(ide,ide->base_io+7u,0x20u,1);  /* issue READ */

    do {
        /* TODO: Timeout needed */
        unsigned int i = IDE_SelfIO_In(ide,ide->alt_io,1);
        if ((i&0x80) == 0) break;
    } while (1);
    IDE_SelfIO_In(ide,ide->base_io+7u,1);

    /* for brevity assume it worked. we're here to bullshit Windows 95 after all */
    for (unsigned int i=0;i < 256;i++)
        IDE_SelfIO_In(ide,ide->base_io+0u,2); /* 16-bit IDE data read */

    /* one more */
    IDE_SelfIO_In(ide,ide->base_io+7u,1);        /* dum de dum reading status */

    /* assume IRQ happened and clear it */
    if (ide->IRQ >= 8)
        IDE_SelfIO_Out(ide,0xA0,0x60u+(unsigned int)ide->IRQ-8u,1);     /* specific EOI */
    else
        IDE_SelfIO_Out(ide,0x20,0x60u+(unsigned int)ide->IRQ,1);       /* specific EOI */
}

/* The same in one round trip into the guest (a stub that makes the same port accesses, see
 * CALLBACK_FakeIOSectorReadStub()) instead of one per port access. The data words go into the
 * caller's buffer with REP INSW, as a BIOS does: only when the sector data is written over it
 * afterwards. Returns false when the stub is not available. */
static bool IDE_FakeV86SectorRead(IDEController *ide,uint8_t drivehead,uint8_t r3,uint8_t r4,uint8_t r5,uint16_t buf_seg,uint16_t buf_off) {
    const RealPt stub = CALLBACK_FakeIOSectorReadStub();
    if (stub == 0) return false;

    const uint32_t old_eax = reg_eax,old_ebx = reg_ebx,old_ecx = reg_ecx,old_edx = reg_edx;
    const uint32_t old_esi = reg_esi,old_edi = reg_edi,old_ebp = reg_ebp;
    const uint16_t old_es = SegValue(es);
    const bool old_df = GETFLAG(DF) != 0;

    reg_edx = ide->base_io;
    reg_ebx = (uint32_t)drivehead | ((uint32_t)r3 << 8u);
    reg_ecx = (uint32_t)r4 | ((uint32_t)r5 << 8u);
    reg_esi = ide->alt_io;
    if (ide->IRQ >= 8) {
        reg_ebp = 0xA0;
        reg_eax = (0x60u + (uint32_t)ide->IRQ - 8u) << 8u;
    }
    else {
        reg_ebp = 0x20;
        reg_eax = (0x60u + (uint32_t)ide->IRQ) << 8u;
    }
    reg_edi = buf_off;
    SegSet16(es,buf_seg);
    CALLBACK_RunRealFar((uint16_t)RealSeg(stub),(uint16_t)RealOff(stub));

    reg_eax = old_eax;
    reg_ebx = old_ebx;
    reg_ecx = old_ecx;
    reg_edx = old_edx;
    reg_esi = old_esi;
    reg_edi = old_edi;
    reg_ebp = old_ebp;
    SegSet16(es,old_es);
    SETFLAGBIT(DF,old_df);
    cpu.direction = old_df ? -1 : 1;
    return true;
}

/* Get physical (not logical INT 13h) geometry */
bool IDE_GetPhysGeometry(unsigned char disk,uint32_t &heads,uint32_t &cyl,uint32_t &sect,uint32_t &size, uint64_t &LBA) {
    IDEController *ide;
    IDEDevice *dev;
    Bitu idx,ms;

    for (idx=0;idx < MAX_IDE_CONTROLLERS;idx++) {
        ide = GetIDEController(idx);
        if (ide == NULL) continue;

        /* for master/slave device... */
        for (ms=0;ms < 2;ms++) {
            dev = ide->device[ms];
            if (dev == NULL) continue;

            if (dev->type == IDE_TYPE_HDD) {
                IDEATADevice *ata = (IDEATADevice*)dev;
                if (ata->bios_disk_index == disk && ata->phys_heads != 0 && ata->phys_sects != 0 && ata->phys_cyls != 0) {
                    heads = ata->phys_heads;
                    sect = ata->phys_sects;
                    cyl = ata->phys_cyls;
                    LBA = ata->LBA;
                    size = 512;
                    return true;
                }
            }
        }
    }

    return false;
}



/* whether an INT 13h call for the disk has to be seen in the registers of this controller (int13fakeio) or by
 * a guest OS that traps its ports in virtual 8086 mode (int13fakev86io), as Windows 95/98/ME do while they look
 * for their drives. EMM386 does not: there the port accesses would only make INT 13h slow. */
static bool IDE_FakesBIOSDisk(IDEController *ide,unsigned char disk) {
    if (!ide->int13fakeio && !(ide->int13fakev86io && IDE_CPU_Is_Vm86() && CPU_IO_IsTrapped(ide->base_io+7u,1))) return false;

    for (unsigned int ms=0;ms < 2;ms++) {
        IDEDevice *dev = ide->device[ms];
        if (dev != NULL && dev->type == IDE_TYPE_HDD && ((IDEATADevice*)dev)->bios_disk_index == disk-0x80+2) return true;
    }

    return false;
}

/* INT 13h extensions */
void IDE_EmuINT13DiskReadByBIOS_LBA(unsigned char disk,uint64_t lba,bool to_buffer,uint16_t buf_seg,uint16_t buf_off) {
    IDEController *ide;
    IDEDevice *dev;
    Bitu idx,ms;

    if (disk < 0x80) return;
    if (lba >= (1ULL << 28ULL)) return; /* this code does not support LBA48 */

    for (idx=0;idx < MAX_IDE_CONTROLLERS;idx++) {
        ide = GetIDEController(idx);
        if (ide == NULL) continue;
        if (!IDE_FakesBIOSDisk(ide,disk)) continue;

        /* TODO: Print a warning message if the IDE controller is busy (debug/warning message) */

        /* TODO: Force IDE state to readiness, abort command, etc. */

        /* for master/slave device... */
        for (ms=0;ms < 2;ms++) {
            dev = ide->device[ms];
            if (dev == NULL) continue;

            /* TODO: Print a warning message if the IDE device is busy or in the middle of a command */

            /* TODO: Forcibly device-reset the IDE device */

            /* Issue I/O to ourself to select drive */
            dev->faked_command = true;
            IDE_SelfIO_In(ide,ide->base_io+7u,1);
            IDE_SelfIO_Out(ide,ide->base_io+6u,0x00+(ms<<4u),1);
            dev->faked_command = false;

            if (dev->type == IDE_TYPE_HDD) {
                IDEATADevice *ata = (IDEATADevice*)dev;
//              static bool int13_fix_wrap_warned = false;
                bool vm86 = IDE_CPU_Is_Vm86();

                if ((ata->bios_disk_index-2) == (disk-0x80)) {
//                  imageDisk *dsk = ata->getBIOSdisk();

                    if (ide->int13fakev86io && vm86) {
                        dev->faked_command = true;

                        /* we MUST clear interrupts.
                         * leaving them enabled causes Win95 (or DOSBox?) to recursively
                         * pagefault and DOSBox to crash. In any case it seems Win95's
                         * IDE driver assumes the BIOS INT 13h code will do this since
                         * it's customary for the BIOS to do it at some point, usually
                         * just before reading the sector data. */
                        CPU_CLI();

                        /* We're in virtual 8086 mode and we're asked to fake I/O as if
                         * executing a BIOS subroutine. Some OS's like Windows 95 rely on
                         * executing INT 13h in virtual 8086 mode: on startup, the ESDI
                         * driver traps IDE ports and then executes INT 13h to watch what
                         * I/O ports it uses. It then uses that information to decide
                         * what IDE hard disk and controller corresponds to what DOS
                         * drive. So to get 32-bit disk access to work in Windows 95,
                         * we have to put on a good show to convince Windows 95 we're
                         * a legitimate BIOS INT 13h call doing its job. */
                        const uint8_t drivehead = (uint8_t)((ms<<4u)+0xE0u+(lba>>24u));
                        const uint8_t r3 = (uint8_t)(lba&0xFF),r4 = (uint8_t)((lba>>8u)&0xFF),r5 = (uint8_t)((lba>>16u)&0xFF);
                        if (!(to_buffer && IDE_FakeV86SectorRead(ide,drivehead,r3,r4,r5,buf_seg,buf_off)))
                            IDE_FakeV86SectorReadPorts(ide,drivehead,r3,r4,r5);

                        ata->abort_normal();
                        dev->faked_command = false;
                    }
                    else {
                        /* hack IDE state as if a BIOS executing IDE disk routines.
                         * This is required if we want IDE emulation to work with Windows 3.11 Windows for Workgroups 32-bit disk access (WDCTRL),
                         * because the driver "tests" the controller by issuing INT 13h calls then reading back IDE registers to see if
                         * they match the C/H/S it requested */
                        dev->feature = 0x00;        /* clear error (WDCTRL test phase 5/C/13) */
                        dev->count = 0x00;      /* clear sector count (WDCTRL test phase 6/D/14) */
                        dev->lba[0] = lba&0xFF;     /* leave sector number the same (WDCTRL test phase 7/E/15) */
                        dev->lba[1] = (lba>>8u)&0xFF;    /* leave cylinder the same (WDCTRL test phase 8/F/16) */
                        dev->lba[2] = (lba>>16u)&0xFF;   /* ...ditto */
                        dev->drivehead = 0xE0u | (ms<<4u) | (lba>>24u); /* drive head and master/slave (WDCTRL test phase 9/10/17) */
                        dev->status = IDE_STATUS_DRIVE_READY|IDE_STATUS_DRIVE_SEEK_COMPLETE; /* status (WDCTRL test phase A/11/18) */
                        dev->allow_writing = true;
                        static bool vm86_warned = false;

                        if (vm86 && !vm86_warned) {
                            LOG_MSG("IDE warning: INT 13h extensions read from virtual 8086 mode.\n");
                            LOG_MSG("             If using Windows 95 OSR2, please set int13fakev86io=true for proper 32-bit disk access\n");
                            vm86_warned = true;
                        }
                    }

                    /* break out, we're done */
                    idx = MAX_IDE_CONTROLLERS;
                    break;
                }
            }
        }
    }
}

/* this is called after INT 13h AH=0x02 READ DISK to change IDE state to simulate the BIOS in action.
 * this is needed for old "32-bit disk drivers" like WDCTRL in Windows 3.11 Windows for Workgroups,
 * which issues INT 13h to read-test and then reads IDE registers to see if they match expectations */
void IDE_EmuINT13DiskReadByBIOS(unsigned char disk,unsigned int cyl,unsigned int head,unsigned sect,bool to_buffer,uint16_t buf_seg,uint16_t buf_off) {
    IDEController *ide;
    IDEDevice *dev;
    Bitu idx,ms;

    if (disk < 0x80) return;

    for (idx=0;idx < MAX_IDE_CONTROLLERS;idx++) {
        ide = GetIDEController(idx);
        if (ide == NULL) continue;
        if (!IDE_FakesBIOSDisk(ide,disk)) continue;

        /* TODO: Print a warning message if the IDE controller is busy (debug/warning message) */

        /* TODO: Force IDE state to readiness, abort command, etc. */

        /* for master/slave device... */
        for (ms=0;ms < 2;ms++) {
            dev = ide->device[ms];
            if (dev == NULL) continue;

            /* TODO: Print a warning message if the IDE device is busy or in the middle of a command */

            /* TODO: Forcibly device-reset the IDE device */

            /* Issue I/O to ourself to select drive */
            dev->faked_command = true;
            IDE_SelfIO_In(ide,ide->base_io+7u,1);
            IDE_SelfIO_Out(ide,ide->base_io+6u,0x00u+(ms<<4u),1);
            dev->faked_command = false;

            if (dev->type == IDE_TYPE_HDD) {
                IDEATADevice *ata = (IDEATADevice*)dev;
                bool vm86 = IDE_CPU_Is_Vm86();

                if ((ata->bios_disk_index-2) == (disk-0x80)) {
                    imageDisk *dsk = ata->getBIOSdisk();

                    /* print warning if INT 13h is being called after the OS changed logical geometry */
                    if (ata->sects != ata->phys_sects || ata->heads != ata->phys_heads || ata->cyls != ata->phys_cyls)
                        LOG_MSG("INT 13 WARNING: I/O issued on drive attached to IDE emulation with changed logical geometry!\n");

                    /* HACK: src/ints/bios_disk.cpp implementation doesn't correctly
                     *       wrap sector numbers across tracks. it fulfills the read
                     *       by counting sectors and reading from C,H,S+i which means
                     *       that if the OS assumes the ability to read across track
                     *       boundaries (as Windows 95 does) we will get invalid
                     *       sector numbers, which in turn fouls up our emulation.
                     *
                     *       Windows 95 OSR2 for example, will happily ask for 63
                     *       sectors starting at C/H/S 30/9/42 without regard for
                     *       track boundaries. */
                    if (sect > dsk->sectors) {
#if 0 /* this warning is pointless */
                        static bool int13_fix_wrap_warned = false;
                        if (!int13_fix_wrap_warned) {
                            LOG_MSG("INT 13h implementation warning: we were given over-large sector number.\n");
                            LOG_MSG("This is normally the fault of DOSBox INT 13h emulation that counts sectors\n");
                            LOG_MSG("without consideration of track boundaries\n");
                            int13_fix_wrap_warned = true;
                        }
#endif

                        do {
                            sect -= dsk->sectors;
                            if ((++head) >= dsk->heads) {
                                head -= dsk->heads;
                                cyl++;
                            }
                        } while (sect > dsk->sectors);
                    }

                    /* translate BIOS INT 13h geometry to IDE geometry */
                    if (ata->geo_translate) {
                        unsigned long lba;

                        if (dsk == NULL) return;
                        lba = (head * dsk->sectors) + (cyl * dsk->sectors * dsk->heads) + sect - 1;
                        sect = (lba % ata->sects) + 1;
                        head = (lba / ata->sects) % ata->heads;
                        cyl = (lba / ata->sects / ata->heads);
                    }

                    if (ide->int13fakev86io && vm86) {
                        dev->faked_command = true;

                        /* we MUST clear interrupts.
                         * leaving them enabled causes Win95 (or DOSBox?) to recursively
                         * pagefault and DOSBox to crash. In any case it seems Win95's
                         * IDE driver assumes the BIOS INT 13h code will do this since
                         * it's customary for the BIOS to do it at some point, usually
                         * just before reading the sector data. */
                        CPU_CLI();

                        /* We're in virtual 8086 mode and we're asked to fake I/O as if
                         * executing a BIOS subroutine. Some OS's like Windows 95 rely on
                         * executing INT 13h in virtual 8086 mode: on startup, the ESDI
                         * driver traps IDE ports and then executes INT 13h to watch what
                         * I/O ports it uses. It then uses that information to decide
                         * what IDE hard disk and controller corresponds to what DOS
                         * drive. So to get 32-bit disk access to work in Windows 95,
                         * we have to put on a good show to convince Windows 95 we're
                         * a legitimate BIOS INT 13h call doing its job. */
                        const uint8_t drivehead = (uint8_t)((ms<<4u)+0xA0u+head);
                        const uint8_t r3 = (uint8_t)sect,r4 = (uint8_t)(cyl&0xFF),r5 = (uint8_t)((cyl>>8u)&0xFF);
                        if (!(to_buffer && IDE_FakeV86SectorRead(ide,drivehead,r3,r4,r5,buf_seg,buf_off)))
                            IDE_FakeV86SectorReadPorts(ide,drivehead,r3,r4,r5);

                        ata->abort_normal();
                        dev->faked_command = false;
                    }
                    else {
                        /* hack IDE state as if a BIOS executing IDE disk routines.
                         * This is required if we want IDE emulation to work with Windows 3.11 Windows for Workgroups 32-bit disk access (WDCTRL),
                         * because the driver "tests" the controller by issuing INT 13h calls then reading back IDE registers to see if
                         * they match the C/H/S it requested */
                        dev->feature = 0x00;        /* clear error (WDCTRL test phase 5/C/13) */
                        dev->count = 0x00;      /* clear sector count (WDCTRL test phase 6/D/14) */
                        dev->lba[0] = sect;     /* leave sector number the same (WDCTRL test phase 7/E/15) */
                        dev->lba[1] = cyl;      /* leave cylinder the same (WDCTRL test phase 8/F/16) */
                        dev->lba[2] = cyl >> 8u;     /* ...ditto */
                        dev->drivehead = 0xA0u | (ms<<4u) | head; /* drive head and master/slave (WDCTRL test phase 9/10/17) */
                        dev->status = IDE_STATUS_DRIVE_READY|IDE_STATUS_DRIVE_SEEK_COMPLETE; /* status (WDCTRL test phase A/11/18) */
                        dev->allow_writing = true;
                        static bool vm86_warned = false;

                        if (vm86 && !vm86_warned) {
                            LOG_MSG("IDE warning: INT 13h read from virtual 8086 mode.\n");
                            LOG_MSG("             If using Windows 95, please set int13fakev86io=true for proper 32-bit disk access\n");
                            vm86_warned = true;
                        }
                    }

                    /* break out, we're done */
                    idx = MAX_IDE_CONTROLLERS;
                    break;
                }
            }
        }
    }
}

/* BIOS hard disk access to a disk attached to IDE emulation (see ide.h) */
static IDEATADevice *IDE_FindBIOSDisk(unsigned int disk_index) {
    for (unsigned int idx=0;idx < MAX_DRIVE_CONTROLLERS;idx++) {
        IDEController *ide = GetIDEController(idx);
        if (ide == NULL) continue;

        for (unsigned int ms=0;ms < 2;ms++) {
            IDEDevice *dev = ide->device[ms];
            if (dev == NULL || dev->type != IDE_TYPE_HDD) continue;

            IDEATADevice *ata = (IDEATADevice*)dev;
            if (ata->bios_disk_index == disk_index) return ata;
        }
    }

    return NULL;
}

bool IDE_BIOS_DiskAttached(unsigned int disk_index) {
    return IDE_FindBIOSDisk(disk_index) != NULL;
}

bool IDE_BIOS_DiskIsSCSI(unsigned int disk_index) {
    const IDEATADevice *ata = IDE_FindBIOSDisk(disk_index);
    return ata != NULL && (ata->controller->scsi != NULL || ata->controller->sata != NULL);
}

bool IDE_HardDiskAttached(unsigned int index) {
    if (index >= MAX_IDE_CONTROLLERS) return false;

    IDEController *ide = GetIDEController(index);
    if (ide == NULL) return false;

    for (unsigned int ms=0;ms < 2;ms++) {
        IDEDevice *dev = ide->device[ms];
        if (dev != NULL && dev->type == IDE_TYPE_HDD) return true;
    }

    return false;
}

bool IDE_BIOS_DiskAccess(unsigned int disk_index,uint64_t lba,unsigned int count,IDEBiosDiskOp op) {
    IDEATADevice *ata = IDE_FindBIOSDisk(disk_index);
    if (ata == NULL) return false;

    const double done = ata->bios_access(lba,count,op,PIC_FullIndex());

    /* the BIOS waits for the drive with interrupts enabled, with the CPU halted up to the next
     * interrupt or the end time (CALLBACK_IdleUntil, as the DOS disk I/O delay) */
    if (done > PIC_FullIndex()) {
        CPU_STI();
        while (CALLBACK_IdleUntil(done));
    }

    return true;
}

/* this is called by src/ints/bios_disk.cpp whenever INT 13h AH=0x00 is called on a hard disk.
 * this gives us a chance to update IDE state as if the BIOS had gone through with a full disk reset as requested. */
void IDE_ResetDiskByBIOS(unsigned char disk) {
    IDEController *ide;
    IDEDevice *dev;
    Bitu idx,ms;

    if (disk < 0x80) return;

    for (idx=0;idx < MAX_IDE_CONTROLLERS;idx++) {
        ide = GetIDEController(idx);
        if (ide == NULL) continue;
        if (!IDE_FakesBIOSDisk(ide,disk)) continue;

        /* TODO: Print a warning message if the IDE controller is busy (debug/warning message) */

        /* TODO: Force IDE state to readiness, abort command, etc. */

        /* for master/slave device... */
        for (ms=0;ms < 2;ms++) {
            dev = ide->device[ms];
            if (dev == NULL) continue;

            /* TODO: Print a warning message if the IDE device is busy or in the middle of a command */

            /* TODO: Forcibly device-reset the IDE device */

            /* Issue I/O to ourself to select drive */
            IDE_SelfIO_In(ide,ide->base_io+7u,1);
            IDE_SelfIO_Out(ide,ide->base_io+6u,0x00+(ms<<4u),1);

            /* TODO: Forcibly device-reset the IDE device */

            if (dev->type == IDE_TYPE_HDD) {
                IDEATADevice *ata = (IDEATADevice*)dev;

                if ((ata->bios_disk_index-2) == (disk-0x80)) {
                    LOG_MSG("IDE %d%c reset by BIOS disk 0x%02x\n",
                        (unsigned int)(idx+1),
                        ms?'s':'m',
                        (unsigned int)disk);

                    if (ide->int13fakev86io && IDE_CPU_Is_Vm86()) {
                        /* issue the DEVICE RESET command */
                        IDE_SelfIO_In(ide,ide->base_io+7u,1);
                        IDE_SelfIO_Out(ide,ide->base_io+7u,0x08,1);

                        IDE_SelfIO_In(ide,ide->base_io+7u,1);

                        /* assume IRQ happened and clear it */
                        if (ide->IRQ >= 8)
                            IDE_SelfIO_Out(ide,0xA0,0x60u+(unsigned int)ide->IRQ-8u,1);     /* specific EOI */
                        else
                            IDE_SelfIO_Out(ide,0x20,0x60u+(unsigned int)ide->IRQ,1);       /* specific EOI */
                    }
                    else {
                        /* Windows 3.1 WDCTRL needs this, or else, it will read the
                         * status register and see something other than DRIVE_READY|SEEK_COMPLETE */
                        dev->writecommand(0x08);

                        /* and then immediately clear the IRQ */
                        if (ide->device[ide->select] != NULL)
                            ide->device[ide->select]->lower_irq();

                        ide->check_device_irq();
                    }
                }
            }
        }
    }
}

static void IDE_DelayedCommand(Bitu pk/*which IDE device*/) {
    IDEEventPack ep(pk);
    const unsigned int idx = ep.interface();
    const unsigned int devidx = ep.device();

    IDEController *ctrl = GetIDEController(idx);
    if (ctrl == NULL) return;

    IDEDevice *dev = ctrl->device[devidx];
    if (dev == NULL) return;

    if (dev->type == IDE_TYPE_HDD) {
        ((IDEATADevice*)dev)->delayed_command();
    }
    else if (dev->type == IDE_TYPE_CDROM) {
        IDEATAPICDROMDevice *atapi = (IDEATAPICDROMDevice*)dev;

        if (dev->state == IDE_DEV_ATAPI_BUSY) {
            switch (dev->command) {
                case 0xA0:/*ATAPI PACKET*/
                    atapi->on_atapi_busy_time();
                    break;
                default:
                    LOG_MSG("Unknown delayed IDE/ATAPI busy wait command\n");
                    dev->abort_error();
                    dev->raise_irq();
                    break;
            }
        }
        else {
            switch (dev->command) {
                case 0xA0:/*ATAPI PACKET*/
                    dev->state = IDE_DEV_ATAPI_PACKET_COMMAND;
                    dev->status = IDE_STATUS_DRIVE_READY|IDE_STATUS_DRIVE_SEEK_COMPLETE|IDE_STATUS_DRQ;
                    dev->count = 0x01;  /* input/output == 0, command/data == 1 */
                    atapi->atapi_cmd_total = 12; /* NTS: do NOT raise IRQ */
                    atapi->atapi_cmd_i = 0;
                    break;
                case 0xA1:/*IDENTIFY PACKET DEVICE (CONTINUED) */
                    dev->state = IDE_DEV_DATA_READ;
                    dev->status = IDE_STATUS_DRQ|IDE_STATUS_DRIVE_READY|IDE_STATUS_DRIVE_SEEK_COMPLETE;
                    atapi->generate_identify_device();
                    atapi->prepare_read(0,512);
                    dev->raise_irq();
                    break;
                default:
                    LOG_MSG("Unknown delayed IDE/ATAPI command\n");
                    dev->abort_error();
                    dev->raise_irq();
                    break;
            }
        }
    }
    else {
        LOG_MSG("Unknown delayed command\n");
        dev->abort_error();
        dev->raise_irq();
    }

    /* some phases begin without an interrupt: the packet of a PACKET command */
    if (ctrl->sata != NULL) ctrl->sata->DriveReady(ctrl->sata_port());
}

void PC98_IDE_UpdateIRQ(void);

void IDEController::check_device_irq() {
    IDEDevice* dev = device[select];
    bool sig = false;

    if (dev) sig = dev->irq_signal && interrupt_enable;

    if (irq_pending != sig) {
        if (sig) raise_irq();
        else lower_irq();
    }
}

void IDEController::raise_irq() {
    irq_pending = true;
    if (IS_PC98_ARCH) {
        PC98_IDE_UpdateIRQ();
    }
    else {
        if (IRQ >= 0) PIC_ActivateIRQ((unsigned int)IRQ);
    }
}

void IDEController::lower_irq() {
    irq_pending = false;
    if (IS_PC98_ARCH) {
        PC98_IDE_UpdateIRQ();
    }
    else {
        if (IRQ >= 0) PIC_DeActivateIRQ((unsigned int)IRQ);
    }
}

unsigned int pc98_ide_select = 0;

IDEController *match_ide_controller(Bitu port) {
    if (IS_PC98_ARCH) {
        return idecontroller[pc98_ide_select];
    }
    else {
        for (unsigned int i=0;i < MAX_IDE_CONTROLLERS;i++) {
            IDEController *ide = idecontroller[i];
            if (ide == NULL) continue;
            if (ide->base_io != 0U && ide->base_io == (port&0xFFF8U)) return ide;
            if (ide->alt_io != 0U && ide->alt_io == (port&0xFFFEU)) return ide;
        }
    }

    return NULL;
}

void IDEDevice::raise_irq() {
    if (controller->scsi != NULL) {
        controller->scsi->TargetReady(controller->scsi_id(this));
        return;
    }
    if (controller->sata != NULL) {
        controller->sata->DriveReady(controller->sata_port());
        return;
    }
    if (!irq_signal) {
        irq_signal = true;
        controller->check_device_irq();
    }
    if (controller->bm != NULL) controller->bm_device_irq();
}


/* ------------------------------------------------------------------------------------------
 * PCI bus master IDE (Intel PIIX3 82371SB / PIIX4 82371AB style)
 *
 * The PCI function has the primary and secondary channels at their legacy ports (programming interface
 * 80h: bus master, both channels in compatibility mode, IRQ 14 and 15) and the bus master registers in
 * the I/O space of BAR4: per channel a command register (start/stop, direction), a status register
 * (active, error, interrupt, drive DMA capable bits) and the address of the Physical Region Descriptor
 * table. A PRD entry is a physical address, a byte count (0 = 64KB) and an end-of-table bit. When a
 * drive has a DMA data block ready (or wants one), the bus master moves it between the drive and
 * memory through the PRD table at the transfer rate of the DMA mode.
 * ------------------------------------------------------------------------------------------ */

Bits RegisterPCIDevice(PCI_Device* device, Bits bus, Bits slot);
bool UnregisterPCIDevice(PCI_Device* device);

static void IDE_BM_TransferDone(Bitu ch);

class IDEBusMaster {
public:
    struct Channel {
        uint8_t cmd = 0;                /* bit 0 start/stop, bit 3 1=write to memory (read from the drive) */
        uint8_t st = 0;                 /* bit 0 active, bit 1 error, bit 2 interrupt, bits 6:5 drive DMA capable */
        uint32_t prd = 0;               /* PRD table address */
        uint32_t prd_cur = 0;           /* next PRD entry */
        uint32_t ent_addr = 0,ent_left = 0;
        bool ent_valid = false,ent_eot = false,exhausted = false;
        IDEDevice *pending = NULL;      /* a drive waiting for the bus master */
        bool busy = false;              /* a block is being transferred (timed) */
        bool used = false;              /* DMA has been used on this channel (logged once) */
    };
    bool piix4;
    Channel ch[2];
    uint16_t base = 0xFFA0;
    bool io_enabled = true,bm_enabled = true;
    IO_ReadHandleObject rd[16];
    IO_WriteHandleObject wr[16];
    PCI_Device *pci = NULL;

    explicit IDEBusMaster(bool p4) : piix4(p4) { }
    ~IDEBusMaster() { uninstall_io(); }

    void install_io();
    void uninstall_io();
    double host_mb_per_s() const { return piix4 ? 33.3 : 16.7; }
    void try_transfer(unsigned int c);
    void stop(unsigned int c);
    uint8_t read(Bitu port);
    void write(Bitu port,uint8_t v);
};

static IDEBusMaster *ide_busmaster = NULL;
static int ide_bm_type = 0;             /* [ide, primary] pci bus master: 0 none, 1 PIIX3, 2 PIIX4 */

static Bitu ide_bm_r(Bitu port,Bitu iolen) {
    if (ide_busmaster == NULL) return ~0ul;
    Bitu v = 0;
    for (Bitu i=0;i < iolen;i++) v |= (Bitu)ide_busmaster->read(port + i) << (8u * i);
    return v;
}

static void ide_bm_w(Bitu port,Bitu val,Bitu iolen) {
    if (ide_busmaster == NULL) return;
    for (Bitu i=0;i < iolen;i++) ide_busmaster->write(port + i,(uint8_t)(val >> (8u * i)));
}

void IDEBusMaster::install_io() {
    uninstall_io();
    if (!io_enabled || base == 0) return;
    for (unsigned int i=0;i < 16;i++) {
        rd[i].Install(base + i,ide_bm_r,IO_MB|IO_MW|IO_MD);
        wr[i].Install(base + i,ide_bm_w,IO_MB|IO_MW|IO_MD);
    }
}

void IDEBusMaster::uninstall_io() {
    for (unsigned int i=0;i < 16;i++) {
        rd[i].Uninstall();
        wr[i].Uninstall();
    }
}

uint8_t IDEBusMaster::read(Bitu port) {
    const unsigned int off = (unsigned int)(port - base) & 15u;
    Channel &c = ch[off >> 3u];
    switch (off & 7u) {
        case 0: return c.cmd;
        case 2: return c.st;
        case 4: case 5: case 6: case 7: return (uint8_t)(c.prd >> (8u * ((off & 7u) - 4u)));
        default: break;
    }
    return 0;
}

void IDEBusMaster::write(Bitu port,uint8_t v) {
    const unsigned int off = (unsigned int)(port - base) & 15u;
    const unsigned int n = off >> 3u;
    Channel &c = ch[n];
    switch (off & 7u) {
        case 0: /* command */
            {
                const bool was = (c.cmd & 1u) != 0;
                c.cmd = v & 0x09u;
                if (!was && (c.cmd & 1u)) {
                    /* start: the bus master begins at the first PRD entry */
                    c.prd_cur = c.prd;
                    c.ent_valid = false;
                    c.exhausted = false;
                    c.st |= 0x01;
                    try_transfer(n);
                }
                else if (was && !(c.cmd & 1u)) {
                    stop(n);
                }
            }
            break;
        case 2: /* status: interrupt and error are cleared by writing 1, the DMA capable bits are read/write */
            c.st = (uint8_t)((c.st & 0x01u) | (c.st & 0x06u & ~v) | (v & 0x60u));
            break;
        case 4: case 5: case 6: case 7: /* PRD table address, dword aligned */
            {
                const unsigned int sh = 8u * ((off & 7u) - 4u);
                c.prd = (c.prd & ~(0xFFu << sh)) | ((uint32_t)v << sh);
                c.prd &= ~3u;
            }
            break;
        default:
            break;
    }
}

void IDEBusMaster::stop(unsigned int n) {
    Channel &c = ch[n];
    c.st &= ~0x01u;
    c.ent_valid = false;
    if (c.busy) {
        PIC_RemoveSpecificEvents(IDE_BM_TransferDone,n);
        c.busy = false;
    }
}

/* move the drive's data block between the drive and memory, if the bus master is started and the
 * direction matches. The drive gets its I/O completion when the block has been transferred. */
void IDEBusMaster::try_transfer(unsigned int n) {
    Channel &c = ch[n];
    IDEDevice *dev = c.pending;

    if (dev == NULL || c.busy || !(c.cmd & 1u) || !bm_enabled) return;
    if (dev->state != IDE_DEV_DATA_READ && dev->state != IDE_DEV_DATA_WRITE) {
        c.pending = NULL;
        return;
    }
    const bool to_mem = dev->state == IDE_DEV_DATA_READ;
    if (to_mem != ((c.cmd & 0x08u) != 0)) return; /* the host set up the other direction */

    unsigned char *buf;
    uint64_t *pos,total;
    if (dev->type == IDE_TYPE_HDD) {
        IDEATADevice *d = static_cast<IDEATADevice*>(dev);
        buf = d->sector; pos = &d->sector_i; total = d->sector_total;
    }
    else {
        IDEATAPICDROMDevice *d = static_cast<IDEATAPICDROMDevice*>(dev);
        buf = d->sector; pos = &d->sector_i; total = d->sector_total;
    }

    Bitu moved = 0;
    while (*pos < total) {
        if (!c.ent_valid) {
            if (c.exhausted) break;
            const uint32_t a = phys_readd(c.prd_cur);
            const uint32_t w = phys_readd(c.prd_cur + 4u);
            c.ent_addr = a & ~1u;
            c.ent_left = w & 0xFFFEu;
            if (c.ent_left == 0) c.ent_left = 0x10000u;
            c.ent_eot = (w & 0x80000000u) != 0;
            c.prd_cur += 8u;
            c.ent_valid = true;
        }
        Bitu k = total - *pos;
        if (k > c.ent_left) k = c.ent_left;
        if (to_mem) {
            for (Bitu i=0;i < k;i++) phys_writeb(c.ent_addr + (PhysPt)i,buf[*pos + i]);
            MEM_CodeWritten(c.ent_addr,k); /* code may have been loaded here */
        }
        else for (Bitu i=0;i < k;i++) buf[*pos + i] = phys_readb(c.ent_addr + (PhysPt)i);
        *pos += k;
        moved += k;
        c.ent_addr += (uint32_t)k;
        c.ent_left -= (uint32_t)k;
        if (c.ent_left == 0) {
            c.ent_valid = false;
            if (c.ent_eot) {
                /* the last PRD entry is done: the bus master is no longer active */
                c.exhausted = true;
                c.st &= ~0x01u;
            }
        }
    }

    if (*pos < total) {
        /* the PRD table ended before the drive's data: the transfer stalls (the host will time out) */
        LOG(LOG_MISC,LOG_DEBUG)("IDE bus master: PRD table too short (%lu of %lu bytes)",(unsigned long)*pos,(unsigned long)total);
        return;
    }

    if (!c.used) {
        c.used = true;
        LOG_MSG("IDE: bus master DMA in use on the %s channel (%s, %lu bytes)",n ? "secondary" : "primary",to_mem ? "read" : "write",(unsigned long)moved);
    }

    /* the block has been moved; it took as long as the DMA mode allows */
    double rate = host_mb_per_s();
    bool instant = false;
    if (dev->type == IDE_TYPE_HDD) {
        IDEATADevice *d = static_cast<IDEATADevice*>(dev);
        rate = (std::min)(rate,d->dma_mb_per_s());
        instant = d->instant;
    }
    else {
        IDEATAPICDROMDevice *d = static_cast<IDEATAPICDROMDevice*>(dev);
        static const double udma[7] = { 16.7, 25.0, 33.3, 44.4, 66.7, 100.0, 133.0 };
        static const double mwdma[3] = { 4.2, 13.3, 16.7 };
        if (d->udma_sel >= 0) rate = (std::min)(rate,udma[d->udma_sel]);
        else if (d->mwdma_sel >= 0) rate = (std::min)(rate,mwdma[d->mwdma_sel]);
        instant = d->instant;
    }
    const double ms = (instant || dev->faked_command) ? 0.001 : (double)moved / (rate * 1000.0);
    c.busy = true;
    PIC_AddEvent(IDE_BM_TransferDone,ms < 0.001 ? 0.001 : ms,n);
}

static void IDE_BM_TransferDone(Bitu n) {
    if (ide_busmaster == NULL || n > 1) return;
    IDEBusMaster::Channel &c = ide_busmaster->ch[n];
    IDEDevice *dev = c.pending;

    c.busy = false;
    c.pending = NULL;
    if (dev == NULL) return;
    if (dev->type == IDE_TYPE_HDD) static_cast<IDEATADevice*>(dev)->io_completion();
    else static_cast<IDEATAPICDROMDevice*>(dev)->io_completion();
}

void IDEController::bm_request(IDEDevice *dev) {
    if (bm == NULL || interface_index > 1) return;
    IDEBusMaster::Channel &c = bm->ch[interface_index];
    c.pending = dev;
    bm->try_transfer(interface_index);
}

void IDEController::bm_device_irq() {
    if (bm == NULL || interface_index > 1) return;
    /* the drive asserted its interrupt: the bus master status shows it */
    bm->ch[interface_index].st |= 0x04u;
}

/* the PCI configuration space of the IDE function */
class PCI_PIIX_IDE_Device : public PCI_Device {
public:
    PCI_PIIX_IDE_Device(bool piix4) : PCI_Device(0x8086,piix4 ? 0x7111 : 0x7010) {
        config[0x08] = piix4 ? 0x01 : 0x00;    /* revision */
        config[0x09] = 0x80;                    /* bus master, both channels in compatibility mode */
        config[0x0A] = 0x01;                    /* IDE controller */
        config[0x0B] = 0x01;                    /* mass storage */
        config[0x0D] = 0x00;                    /* latency timer */
        config[0x0E] = 0x00;                    /* header type */
        host_writew(config+0x04,0x0005);        /* I/O space and bus master enabled */
        host_writew(config+0x06,0x0280);        /* medium DEVSEL, fast back-to-back */
        host_writew(config_writemask+0x04,0x0005);
        config_writemask[0x0D] = 0xF0;
        /* BAR4: bus master registers, 16 bytes of I/O space */
        host_writed(config+0x20,(uint32_t)ide_busmaster->base | 0x01u);
        host_writed(config_writemask+0x20,0x0000FFF0u);
        /* IDETIM primary/secondary (decode enable), SIDETIM, and on PIIX4 UDMACTL/UDMATIM */
        host_writew(config+0x40,0x8000);
        host_writew(config+0x42,0x8000);
        for (unsigned int i=0x40;i < 0x4C;i++) config_writemask[i] = 0xFF;
    }
    bool config_saved_elsewhere() const override { return true; } /* component "IDE" */
    void config_written(uint8_t regnum,Bitu iolen) override {
        (void)regnum; (void)iolen;
        if (ide_busmaster == NULL) return;
        const uint16_t nb = (uint16_t)(host_readd(config+0x20) & 0xFFF0u);
        const bool io = (config[0x04] & 0x01) != 0;
        ide_busmaster->bm_enabled = (config[0x04] & 0x04) != 0;
        if (nb != ide_busmaster->base || io != ide_busmaster->io_enabled) {
            ide_busmaster->base = nb;
            ide_busmaster->io_enabled = io;
            ide_busmaster->install_io();
        }
    }
};

/* power-on: the PCI bus has been reset, the IDE function goes back on it */
static void IDE_BM_Destroy();

/* pci_reset: the PCI bus emulation has just been reset and deleted its devices (power-on), so the old
 * configuration space object is gone. Otherwise (IDE reinitialized on a VM reset) it is still on the bus. */
static void IDE_BM_Create(bool pci_reset) {
    if (ide_busmaster != NULL && pci_reset) ide_busmaster->pci = NULL;
    IDE_BM_Destroy();
    if (ide_bm_type == 0) return;
    if (!has_pcibus_enable()) {
        LOG_MSG("IDE: pci bus master needs the PCI bus ([dosbox] enable pci bus=true)");
        return;
    }
    ide_busmaster = new IDEBusMaster(ide_bm_type == 2);
    for (unsigned int i=0;i < 2;i++) {
        IDEController *c = idecontroller[i];
        if (c != NULL && c->base_io == IDE_default_bases[i]) {
            c->bm = ide_busmaster;
            IO_SetPCIDataPort(i,c->base_io); /* on the PCI bus: no ISA bus delay per word */
        }
    }
    ide_busmaster->pci = new PCI_PIIX_IDE_Device(ide_busmaster->piix4);
    /* Intel puts the PIIX at PCI device 7 */
    if (RegisterPCIDevice(ide_busmaster->pci,0,7) < 0 && RegisterPCIDevice(ide_busmaster->pci,-1,-1) < 0) {
        delete ide_busmaster->pci;
        ide_busmaster->pci = NULL;
        return;
    }
    for (auto &c : ide_busmaster->ch) {
        c.cmd = 0;
        c.st = 0x00; /* the BIOS sets the drive DMA capable bits */
        c.pending = NULL;
        c.busy = false;
    }
    ide_busmaster->io_enabled = ide_busmaster->bm_enabled = true;
    ide_busmaster->install_io();
    LOG_MSG("IDE: PCI bus master IDE (%s) at I/O %04Xh",ide_busmaster->piix4 ? "PIIX4" : "PIIX3",ide_busmaster->base);
}

static void IDE_BM_OnPowerOn(Section *sec) {
    (void)sec;
    IDE_BM_Create(true);
}

/* What a PC BIOS does at POST for a drive on a bus master IDE controller (Windows 9x relies on it):
 * the drive goes into the fastest DMA mode the controller and the drive's ATA standard have in
 * common, the PIIX timing registers are programmed for it, and the bus master status register says
 * that the drive is DMA capable. */
static void IDE_BM_BiosSetupDrive(unsigned int ch,unsigned int drv) {
    if (ide_busmaster == NULL || ide_busmaster->pci == NULL || ch > 1 || drv > 1) return;
    IDEController *c = idecontroller[ch];
    if (c == NULL || c->bm != ide_busmaster) return;
    IDEDevice *d = c->device[drv];
    if (d == NULL) return;

    const int L = d->ata_level();
    int udma = -1,mw = -1;
    if (ide_busmaster->piix4 && (ata_level_udma(L) & 0x04)) udma = 2;  /* PIIX4: Ultra DMA mode 2 */
    else mw = (ata_level_mdma(L) & 0x04) ? 2 : 0;                       /* PIIX3: multiword DMA mode 2 */
    if (d->type == IDE_TYPE_HDD) {
        IDEATADevice *a = static_cast<IDEATADevice*>(d);
        a->udma_sel = udma; a->mwdma_sel = mw;
    }
    else {
        IDEATAPICDROMDevice *a = static_cast<IDEATAPICDROMDevice*>(d);
        a->udma_sel = udma; a->mwdma_sel = mw;
    }

    uint8_t *cfg = ide_busmaster->pci->config;
    uint16_t idetim = host_readw(cfg + 0x40 + ch*2u);
    /* decode enable, IORDY sample point 3 clocks, recovery 1 clock; fast timing, IORDY, prefetch for the drive */
    idetim |= 0xA300u | (drv ? 0x4070u : 0x0007u);
    host_writew(cfg + 0x40 + ch*2u,idetim);
    if (drv) cfg[0x44] |= ch ? 0xB0 : 0x0B; /* SIDETIM: slave timing */
    if (ide_busmaster->piix4) {
        const unsigned int bit = ch*2u + drv;
        if (udma >= 0) {
            cfg[0x48] |= (uint8_t)(1u << bit);
            uint16_t ut = host_readw(cfg + 0x4A);
            ut = (uint16_t)((ut & ~(3u << (bit*4u))) | (2u << (bit*4u)));
            host_writew(cfg + 0x4A,ut);
        }
        else {
            cfg[0x48] &= (uint8_t)~(1u << bit);
        }
    }
    ide_busmaster->ch[ch].st |= (uint8_t)(0x20u << drv);
    LOG(LOG_MISC,LOG_DEBUG)("IDE: BIOS set the %s %s drive to %s mode %d",ch ? "secondary" : "primary",drv ? "slave" : "master",
        udma >= 0 ? "Ultra DMA" : "multiword DMA",udma >= 0 ? udma : mw);
}

void IDE_BM_BiosSetup(void) {
    for (unsigned int ch=0;ch < 2;ch++)
        for (unsigned int drv=0;drv < 2;drv++)
            IDE_BM_BiosSetupDrive(ch,drv);
}

static void IDE_BM_Destroy() {
    if (ide_busmaster == NULL) return;
    for (unsigned int i=0;i < MAX_IDE_CONTROLLERS;i++)
        if (idecontroller[i] != NULL && idecontroller[i]->bm == ide_busmaster) idecontroller[i]->bm = NULL;
    if (ide_busmaster->pci != NULL && UnregisterPCIDevice(ide_busmaster->pci)) delete ide_busmaster->pci;
    ide_busmaster->pci = NULL;
    for (unsigned int i=0;i < 2;i++) {
        PIC_RemoveSpecificEvents(IDE_BM_TransferDone,i);
        IO_SetPCIDataPort(i,~(Bitu)0);
    }
    delete ide_busmaster;
    ide_busmaster = NULL;
}

int IDEDevice::ata_level() const {
    return controller != NULL ? controller->ata_level() : 8;
}

/* a data block is ready (DRQ): a PIO transfer interrupts the host, a DMA transfer is done by the bus master */
void IDEDevice::data_phase_ready() {
    if (dma_cmd && controller->bm != NULL) controller->bm_request(this);
    else raise_irq();
}

void IDEDevice::lower_irq() {
    if (irq_signal) {
        irq_signal = false;
        controller->check_device_irq();
    }
}

Bitu IDEDevice::data_read(Bitu iolen) {
    (void)iolen;//UNUSED
    return 0xAAAAU;
}

void IDEDevice::data_write(Bitu v,Bitu iolen) {
    (void)iolen;//UNUSED
    (void)v;//UNUSED
}

IDEDevice::IDEDevice(IDEController *c,bool _slave) {
    type = IDE_TYPE_NONE;
    slave = _slave;
    controller = c;
    asleep = false;
    motor_on = true;
    irq_signal = false;
    allow_writing = true;
    state = IDE_DEV_READY;
    feature = count = lba[0] = lba[1] = lba[2] = command = drivehead = 0;
    hob_feature = hob_count = hob_lba[0] = hob_lba[1] = hob_lba[2] = 0;
    status = IDE_STATUS_DRIVE_READY | IDE_STATUS_DRIVE_SEEK_COMPLETE;

    faked_command = false;
    ide_select_delay = 0.5; /* 500us */
    ide_spinup_delay = 3000; /* 3 seconds */
    ide_spindown_delay = 1000; /* 1 second */
    ide_identify_command_delay = 0.01; /* 10us */
}

/* the registers identify the kind of device after a reset or diagnostics:
 * ATA count=1 sector=1 cylinder=0000h, ATAPI cylinder=EB14h */
void IDEDevice::set_signature() {
    count = 0x01;
    lba[0] = 0x01;
    lba[1] = 0x00;
    lba[2] = 0x00;
    drivehead &= 0x10;
}

/* EXECUTE DEVICE DIAGNOSTIC: the device passes (error register 01h) and shows its signature */
void IDEDevice::execute_device_diagnostic() {
    PIC_RemoveSpecificEvents(IDE_DelayedCommand,IDEEventPack(controller->interface_index,slave?1u:0u).get());
    state = IDE_DEV_READY;
    allow_writing = true;
    command = 0x90;
    set_signature();
    feature = 0x01;
    status = IDE_STATUS_DRIVE_READY | IDE_STATUS_DRIVE_SEEK_COMPLETE;
}

void IDEDevice::abort_with_error(uint8_t err) {
    abort_error();
    feature = err;
    raise_irq();
}

/* IDE controller -> upon writing bit 2 of alt (0x3F6) */
void IDEDevice::host_reset_complete() {
    status = 0x00;
    asleep = false;
    allow_writing = true;
    state = IDE_DEV_READY;
    set_signature();

    /* device passed, according to ATA standard regarding result of diagnostics test. */
    /* NTS: The Linux kernel WILL NOT talk to this IDE emulation unless we signal success through
     *      the feature/error register. If we don't respond this way, then according to the
     *      source code, it considers what we provide a possibly phantom drive. See Linux kernel
     *      6.1.29 drivers/ata/libata-sff.c, functions ata_sff_softreset, ata_sff_dev_classify.
     *      Another side effect of failing to set feature is that the Linux kernel will talk to
     *      our hard drive emulation though with a warning about diagnostics failure, but will
     *      then completely ignore any ATAPI CD-ROM emulation we provide.
     *
     *      Windows XP never issues a reset or DIAGNOSTIC to the drive and doesn't care, apparently. */
    feature = 0x01;

    status = IDE_STATUS_DRIVE_READY | IDE_STATUS_DRIVE_SEEK_COMPLETE;
}

void IDEDevice::host_reset_begin() {
    status = 0xFF;
    asleep = false;
    allow_writing = true;
    state = IDE_DEV_BUSY;
}

IDEDevice::~IDEDevice() {
}

void IDEDevice::abort_silent() {
    assert(controller != NULL);

    /* a command was written while another is in progress */
    state = IDE_DEV_READY;
    allow_writing = true;
    command = 0x00;
    status = IDE_STATUS_ERROR | IDE_STATUS_DRIVE_READY | IDE_STATUS_DRIVE_SEEK_COMPLETE;
}

void IDEDevice::abort_error() {
    assert(controller != NULL);
    LOG_MSG("IDE abort dh=0x%02x with error on 0x%03x\n",drivehead,controller->base_io);

    /* a command was written while another is in progress */
    state = IDE_DEV_READY;
    allow_writing = true;
    command = 0x00;
    feature = 0x04; /* ABRT */
    status = IDE_STATUS_ERROR | IDE_STATUS_DRIVE_READY | IDE_STATUS_DRIVE_SEEK_COMPLETE;
}

void IDEDevice::abort_normal() {
    /* a command was written while another is in progress */
    state = IDE_DEV_READY;
    allow_writing = true;
    command = 0x00;
    status = IDE_STATUS_DRIVE_READY | IDE_STATUS_DRIVE_SEEK_COMPLETE;
}

void IDEDevice::interface_wakeup() {
    if (asleep) {
        asleep = false;
    }
}

bool IDEDevice::command_interruption_ok(uint8_t cmd) {
    /* apparently this is OK, if the Linux kernel is doing it:
     * writing the same command byte as the one in progress, OR, issuing
     * Device Reset while another command is waiting for data read/write */
    if (cmd == command) return true;
    if (state != IDE_DEV_READY && state != IDE_DEV_BUSY && cmd == 0x08) {
        LOG_MSG("Device reset while another (%02x) is in progress (state=%u). Aborting current command to begin another\n",command,state);
        abort_silent();
        return true;
    }

    if (state != IDE_DEV_READY) {
        LOG_MSG("Command %02x written while another (%02x) is in progress (state=%u). Aborting current command\n",cmd,command,state);
        abort_error();
        return false;
    }

    return true;
}

void IDEDevice::writecommand(uint8_t cmd) {
    if (!command_interruption_ok(cmd))
        return;

    /* if the drive is asleep, then writing a command wakes it up */
    interface_wakeup();

    /* drive is ready to accept command */
    switch (cmd) {
        default:
            LOG_MSG("Unknown IDE command %02X\n",cmd);
            abort_error();
            break;
    }
}

void IDEATAPICDROMDevice::writecommand(uint8_t cmd) {
    const unsigned int pk = IDEEventPack(controller->interface_index,slave?1u:0u).get();

    if (!command_interruption_ok(cmd))
        return;

    /* a device in sleep mode only responds to a reset */
    if (power_state == 4 && cmd != 0x08) {
        command = cmd;
        abort_with_error(0x04/*ABRT*/);
        return;
    }

    /* if the drive is asleep, then writing a command wakes it up */
    interface_wakeup();

    /* drive is ready to accept command */
    allow_writing = false;
    command = cmd;
    dma_cmd = false;

    /* ATA-level commands follow the ATA standard of the controller; the PACKET feature set (and the
     * IDENTIFY DEVICE/READ SECTORS signature responses) are there in any case */
    if (cmd != 0xA0 && cmd != 0xA1 && cmd != 0x08 && cmd != 0xEC && cmd != 0x20 && !ata_opcode_defined(cmd,ata_level())) {
        LOG(LOG_MISC,LOG_DEBUG)("IDE/ATAPI command %02X is not part of ATA-%d",cmd,ata_level());
        abort_error();
        allow_writing = true;
        count = 0x03;
        feature = 0x04; /* ABRT */
        raise_irq();
        return;
    }

    switch (cmd) {
        case 0x00: /* NOP: always aborted */
            abort_with_error(0x04/*ABRT*/);
            count = 0x01; lba[0] = 0x01; lba[1] = 0x14; lba[2] = 0xEB;
            break;
        case 0xA2: /* SERVICE: overlapped commands are not supported, there is nothing to service */
            abort_with_error(0x04/*ABRT*/);
            break;
        case 0xDA: /* GET MEDIA STATUS */
            {
                const uint8_t e = rmsn_enabled ? atapi_media_status_bits(this) : 0;
                if (e != 0) {
                    abort_with_error(e);
                }
                else {
                    status = IDE_STATUS_DRIVE_READY|IDE_STATUS_DRIVE_SEEK_COMPLETE;
                    state = IDE_DEV_READY;
                    allow_writing = true;
                    raise_irq();
                }
            }
            break;
        case 0x08: /* DEVICE RESET */
            rmsn_enabled = rmsn_mc = rmsn_mcr = false;
            read_retries = IDE_CD_READ_RETRIES;
            no_ecc = false;
            status = 0x00;
            drivehead &= 0x10;
            count = 0x01;
            lba[0] = 0x01;
            feature = 0x01;
            lba[1] = 0x14;  /* <- magic ATAPI identification */
            lba[2] = 0xEB;
            /* NTS: Testing suggests that ATAPI devices do NOT trigger an IRQ on receipt of this command */
            allow_writing = true;
            break;
        case 0x20: /* READ SECTOR */
            abort_normal();
            status = IDE_STATUS_ERROR|IDE_STATUS_DRIVE_READY;
            drivehead &= 0x30;
            count = 0x01;
            lba[0] = 0x01;
            feature = 0x04; /* abort */
            lba[1] = 0x14;  /* <- magic ATAPI identification */
            lba[2] = 0xEB;
            raise_irq();
            allow_writing = true;
            break;
        case 0xA0: /* ATAPI PACKET */
            if ((feature & 1) && !has_dma()) {
                /* DMA needs a bus master on the controller */
                LOG(LOG_MISC,LOG_DEBUG)("ATAPI: PACKET with DMA, but there is no bus master");
                abort_error();
                count = 0x03; /* no more data (command/data=1, input/output=1) */
                feature = 0x04; /* ABRT */
                raise_irq();
            }
            else {
                dma_cmd = (feature & 1) != 0;
                state = IDE_DEV_BUSY;
                status = IDE_STATUS_BUSY;
                atapi_to_host = (feature >> 2) & 1; /* 0=to device 1=to host */
                host_maximum_byte_count = ((unsigned int)lba[2] << 8) + (unsigned int)lba[1]; /* LBA field bits 23:8 are byte count */
                if (host_maximum_byte_count == 0) host_maximum_byte_count = 0x10000UL;
                PIC_RemoveSpecificEvents(IDE_DelayedCommand,pk);
                PIC_AddEvent(IDE_DelayedCommand,(faked_command ? 0.000001 : 0.25)/*ms*/,pk);
            }
            break;
        case 0xA1: /* IDENTIFY PACKET DEVICE */
            state = IDE_DEV_BUSY;
            status = IDE_STATUS_BUSY;
            PIC_RemoveSpecificEvents(IDE_DelayedCommand,pk);
            PIC_AddEvent(IDE_DelayedCommand,(faked_command ? 0.000001 : ide_identify_command_delay),pk);
            break;
        case 0xEC: /* IDENTIFY DEVICE */
            /* "devices that implement the PACKET command set shall post command aborted and place PACKET command feature
               set in the appropriate fields". We have to do this. Unlike OAKCDROM.SYS Windows 95 appears to autodetect
               IDE devices by what they do when they're sent command 0xEC out of the blue---Microsoft didn't write their
               IDE drivers to use command 0x08 DEVICE RESET. */
            abort_normal();
            status = IDE_STATUS_ERROR|IDE_STATUS_DRIVE_READY;
            drivehead &= 0x30;
            count = 0x01;
            lba[0] = 0x01;
            feature = 0x04; /* abort */
            lba[1] = 0x14;  /* <- magic ATAPI identification */
            lba[2] = 0xEB;
            raise_irq();
            allow_writing = true;
            break;
        case 0xEF: /* SET FEATURES */
            {
                bool ok = ata_setfeature_defined((uint8_t)(feature & 0xFFu),ata_level());
                const uint8_t sc = (uint8_t)(count & 0xFFu);
                switch (ok ? (feature & 0xFFu) : 0x100u) {
                    case 0x03: /* set transfer mode */
                        if (sc <= 0x01 || (sc & 0xF8u) == 0x08) { if ((sc & 0xF8u) == 0x08 && (sc & 7u) > 4) ok = false; }
                        else if ((sc & 0xF8u) == 0x20 && has_dma() && (ata_level_mdma(ata_level()) & (1u << (sc & 7u)))) { mwdma_sel = sc & 7; udma_sel = -1; }
                        else if ((sc & 0xF8u) == 0x40 && has_dma() && (sc & 7u) <= 5 && (ata_level_udma(ata_level()) & (1u << (sc & 7u)))) { udma_sel = sc & 7; mwdma_sel = -1; }
                        else ok = false;
                        break;
                    case 0x95: /* enable Media Status Notification */
                        lba[1] = 0x00;                                          /* version */
                        lba[2] = (uint16_t)((rmsn_enabled ? 0x01 : 0x00) |      /* PENA: was enabled */
                            0x02 |                                              /* LOCK: the tray can be locked */
                            0x04);                                              /* PEJ: power eject */
                        rmsn_enabled = true;
                        rmsn_mc = rmsn_mcr = false;
                        locked = false; /* "clears any previous media lock state" */
                        break;
                    case 0x31: /* disable Media Status Notification: the media is left unlocked */
                        if (rmsn_enabled) locked = false;
                        rmsn_enabled = rmsn_mc = rmsn_mcr = false;
                        break;
                    case 0x66: /* disable reverting to power on defaults */
                    case 0xCC: /* enable reverting to power on defaults */
                        break;
                    default:
                        ok = false;
                        break;
                }
                if (ok) {
                    status = IDE_STATUS_DRIVE_READY|IDE_STATUS_DRIVE_SEEK_COMPLETE;
                    state = IDE_DEV_READY;
                }
                else {
                    LOG(LOG_MISC,LOG_DEBUG)("ATAPI SET FEATURES %02xh SC=%02x SN=%02x CL=%02x CH=%02x",feature,count,lba[0],lba[1],lba[2]);
                    abort_error();
                }
            }
            allow_writing = true;
            raise_irq();
            break;
        case 0xE2: case 0x96: /* STANDBY (sector count = standby timer) */
        case 0xE3: case 0x97: /* IDLE (sector count = standby timer) */
            {
                /* the timer sets how long the disc keeps spinning when idle */
                const uint8_t v = (uint8_t)(count & 0xFFu);
                if (v == 0) spindown_timeout = 86400000.0; /* disabled */
                else if (v <= 240) spindown_timeout = v * 5000.0;
                else if (v <= 251) spindown_timeout = (v - 240) * 30.0 * 60000.0;
                else spindown_timeout = 21.0 * 60000.0;
                if (cmd == 0xE3 || cmd == 0x97) {
                    power_state = 2;
                    power_event = 0x02;
                }
                else {
                    if (loading_mode == LOAD_READY || loading_mode == LOAD_DISC_READIED) {
                        loading_mode = LOAD_IDLE;
                        rb_valid = false;
                        PIC_RemoveSpecificEvents(IDE_ATAPI_SpinDown,pk);
                    }
                    power_state = 3;
                    power_event = 0x02;
                }
                status = IDE_STATUS_DRIVE_READY|IDE_STATUS_DRIVE_SEEK_COMPLETE;
                state = IDE_DEV_READY;
                allow_writing = true;
                raise_irq();
            }
            break;
        case 0xE0: case 0x94: /* STANDBY IMMEDIATE */
        case 0xE6: case 0x99: /* SLEEP */
            /* the disc stops */
            if (loading_mode == LOAD_READY || loading_mode == LOAD_DISC_READIED) {
                loading_mode = LOAD_IDLE;
                rb_valid = false;
                PIC_RemoveSpecificEvents(IDE_ATAPI_SpinDown,pk);
            }
            power_state = (cmd == 0xE6 || cmd == 0x99) ? 4 : 3;
            power_event = 0x02;
            status = IDE_STATUS_DRIVE_READY|IDE_STATUS_DRIVE_SEEK_COMPLETE;
            state = IDE_DEV_READY;
            allow_writing = true;
            raise_irq();
            break;
        case 0xE1: case 0x95: /* IDLE IMMEDIATE */
            power_state = 2;
            power_event = 0x02;
            status = IDE_STATUS_DRIVE_READY|IDE_STATUS_DRIVE_SEEK_COMPLETE;
            state = IDE_DEV_READY;
            allow_writing = true;
            raise_irq();
            break;
        case 0xE5: case 0x98: /* CHECK POWER MODE */
            /* sector count: 00h standby (disc stopped), 80h idle, FFh active */
            if (loading_mode == LOAD_IDLE || loading_mode == LOAD_NO_DISC || power_state >= 3) count = 0x00;
            else if (power_state == 2) count = 0x80;
            else count = 0xFF;
            status = IDE_STATUS_DRIVE_READY|IDE_STATUS_DRIVE_SEEK_COMPLETE;
            state = IDE_DEV_READY;
            allow_writing = true;
            raise_irq();
            break;
        default:
            /* other ATA commands do not apply to a packet device */
            LOG(LOG_MISC,LOG_DEBUG)("IDE/ATAPI command %02X not supported by a packet device",cmd);
            abort_error();
            allow_writing = true;
            count = 0x03; /* no more data (command/data=1, input/output=1) */
            feature = 0x04; /* ABRT */
            raise_irq();
            break;
    }
}

/* ------------------------------------------------------------------------------------------
 * ATA hard disk: feature sets up to ATA8-ACS
 *
 * SMART (attributes from the drive model, off-line data collection, self-tests, error and self-test
 * logs), General Purpose Logging, SCT Command Transport, Host Protected Area with the SET MAX
 * security extensions, Device Configuration Overlay, Security, Streaming, Write-Read-Verify, NV Cache,
 * Trusted Computing (protocol 00h), DOWNLOAD MICROCODE, WRITE UNCORRECTABLE, READ/WRITE LONG and
 * the commands of the earlier ATA standards. Settings that a real drive keeps in non-volatile memory
 * last as long as the emulator runs; a hardware reset (VM reset) does what the standard says it does.
 * ------------------------------------------------------------------------------------------ */


unsigned int IDEATADevice::sector_cmd_flags(uint8_t cmd) const {
    switch (cmd) {
        case 0x20: case 0x21: return ATAC_READ;                                     /* READ SECTOR(S) */
        case 0x22: case 0x23: return ATAC_READ|ATAC_LONG;                           /* READ LONG (ATA-1..3) */
        case 0x24: return ATAC_READ|ATAC_EXT;                                       /* READ SECTOR(S) EXT */
        case 0x25: return ATAC_READ|ATAC_EXT|ATAC_DMA;                              /* READ DMA EXT */
        case 0x26: return ATAC_READ|ATAC_EXT|ATAC_DMA|ATAC_QUEUED;                  /* READ DMA QUEUED EXT */
        case 0x29: return ATAC_READ|ATAC_EXT|ATAC_MULT;                             /* READ MULTIPLE EXT */
        case 0x2A: return ATAC_READ|ATAC_EXT|ATAC_DMA|ATAC_STREAM;                  /* READ STREAM DMA EXT */
        case 0x2B: return ATAC_READ|ATAC_EXT|ATAC_STREAM;                           /* READ STREAM EXT */
        case 0x30: case 0x31: return ATAC_WRITE;                                    /* WRITE SECTOR(S) */
        case 0x32: case 0x33: return ATAC_WRITE|ATAC_LONG;                          /* WRITE LONG (ATA-1..3) */
        case 0x34: return ATAC_WRITE|ATAC_EXT;                                      /* WRITE SECTOR(S) EXT */
        case 0x35: return ATAC_WRITE|ATAC_EXT|ATAC_DMA;                             /* WRITE DMA EXT */
        case 0x36: return ATAC_WRITE|ATAC_EXT|ATAC_DMA|ATAC_QUEUED;                 /* WRITE DMA QUEUED EXT */
        case 0x39: return ATAC_WRITE|ATAC_EXT|ATAC_MULT;                            /* WRITE MULTIPLE EXT */
        case 0x3A: return ATAC_WRITE|ATAC_EXT|ATAC_DMA|ATAC_STREAM;                 /* WRITE STREAM DMA EXT */
        case 0x3B: return ATAC_WRITE|ATAC_EXT|ATAC_STREAM;                          /* WRITE STREAM EXT */
        case 0x3C: return ATAC_WRITE|ATAC_WVERIFY;                                  /* WRITE VERIFY (ATA-1..3) */
        case 0x3D: return ATAC_WRITE|ATAC_EXT|ATAC_DMA|ATAC_FUA;                    /* WRITE DMA FUA EXT */
        case 0x3E: return ATAC_WRITE|ATAC_EXT|ATAC_DMA|ATAC_QUEUED|ATAC_FUA;        /* WRITE DMA QUEUED FUA EXT */
        case 0x40: case 0x41: return ATAC_VERIFY;                                   /* READ VERIFY SECTOR(S) */
        case 0x42: return ATAC_VERIFY|ATAC_EXT;                                     /* READ VERIFY SECTOR(S) EXT */
        case 0xC4: return ATAC_READ|ATAC_MULT;                                      /* READ MULTIPLE */
        case 0xC5: return ATAC_WRITE|ATAC_MULT;                                     /* WRITE MULTIPLE */
        case 0xC7: return ATAC_READ|ATAC_DMA|ATAC_QUEUED;                           /* READ DMA QUEUED */
        case 0xC8: case 0xC9: return ATAC_READ|ATAC_DMA;                            /* READ DMA */
        case 0xCA: case 0xCB: return ATAC_WRITE|ATAC_DMA;                           /* WRITE DMA */
        case 0xCC: return ATAC_WRITE|ATAC_DMA|ATAC_QUEUED;                          /* WRITE DMA QUEUED */
        case 0xCE: return ATAC_WRITE|ATAC_EXT|ATAC_MULT|ATAC_FUA;                   /* WRITE MULTIPLE FUA EXT */
        default: break;
    }
    return 0;
}

bool IDEATADevice::has_dma() const {
    return controller != NULL && (controller->bm != NULL || controller->sata != NULL);
}

bool IDEATADevice::f_ncq() const {
    return controller != NULL && controller->sata != NULL && f_lba48();
}

/* ---- generic data transfers ---- */

void IDEATADevice::command_ok() {
    xk = XK_NONE;
    state = IDE_DEV_READY;
    status = IDE_STATUS_DRIVE_READY|IDE_STATUS_DRIVE_SEEK_COMPLETE;
    allow_writing = true;
    raise_irq();
}

void IDEATADevice::finish_at(double at,uint8_t err) {
    xk = XK_FINISH;
    fin_err = err;
    state = IDE_DEV_BUSY;
    status = IDE_STATUS_BUSY;
    schedule(at);
}

void IDEATADevice::buf_load_block() {
    size_t n = xbuf.size() - xbuf_pos;
    const size_t blk = dma_cmd ? sizeof(sector) : xbuf_block;

    if (n > blk) n = blk;
    if (xk == XK_IN) memcpy(sector,xbuf.data() + xbuf_pos,n);
    state = (xk == XK_IN) ? IDE_DEV_DATA_READ : IDE_DEV_DATA_WRITE;
    status = IDE_STATUS_DRIVE_READY|IDE_STATUS_DRIVE_SEEK_COMPLETE|IDE_STATUS_DRQ;
    if (xk == XK_IN) prepare_read(0,n);
    else prepare_write(0,n);
}

void IDEATADevice::buf_data_in(double at) {
    if (xbuf.empty()) {
        finish_at(at);
        return;
    }
    xbuf_pos = 0;
    xk = XK_IN_PENDING;
    state = IDE_DEV_BUSY;
    status = IDE_STATUS_BUSY;
    schedule(at);
}

void IDEATADevice::buf_data_out(size_t len) {
    xbuf.assign(len,0);
    xbuf_pos = 0;
    if (len == 0) {
        buf_out_done();
        return;
    }
    xk = XK_OUT;
    buf_load_block();
    /* PIO data-out: the first block is asked for without an interrupt */
    if (dma_cmd) data_phase_ready();
}

/* the command's 512-byte data blocks have been received */
void IDEATADevice::buf_out_done() {
    const double now = PIC_FullIndex();
    const double overhead = instant ? 0.00001 : IDE_HD_COMMAND_MS;

    xk = XK_NONE;
    switch (command) {
        case 0xE8: /* WRITE BUFFER */
            memcpy(rw_buffer,xbuf.data(),512);
            finish_at(now + overhead);
            break;
        case 0x2F: case 0x3F: case 0x47: case 0x57: /* WRITE LOG (DMA) EXT */
            write_log_done(true,(uint8_t)lba[0],(unsigned int)(lba[2] & 0xFFu) | ((unsigned int)hob_lba[0] << 8u));
            break;
        case 0xB0: /* SMART WRITE LOG */
            write_log_done(false,(uint8_t)lba[0],0);
            break;
        case 0xB1: /* DEVICE CONFIGURATION SET */
        case 0xF9: /* SET MAX SET PASSWORD / UNLOCK */
            if (command == 0xB1) {
                const uint8_t *d = xbuf.data();
                uint8_t sum = 0;
                for (unsigned int i=0;i < 512;i++) sum += d[i];
                const uint16_t w0 = host_readw(d+0),w1 = host_readw(d+2),w2 = host_readw(d+4),w7 = host_readw(d+14),w21 = host_readw(d+42);
                const uint64_t maxlba = (uint64_t)host_readw(d+6) | ((uint64_t)host_readw(d+8) << 16u) | ((uint64_t)host_readw(d+10) << 32u);
                bool ok = (w0 == 0x0002) && (d[510] != 0xA5 || sum == 0);
                if (ok && LBA < native_LBA) ok = false;                         /* a host protected area is set */
                if (ok && !(w1 & 1)) ok = false;                                /* multiword DMA mode 0 can't go */
                if (ok && mwdma_sel >= 0 && !(w1 & (1u << mwdma_sel))) ok = false; /* the selected mode can't go */
                if (ok && udma_sel >= 0 && !(w2 & (1u << udma_sel))) ok = false;
                if (ok && (w1 & 4) && !(w1 & 2)) ok = false;                    /* modes below a supported one stay */
                if (ok) for (unsigned int m=1;m < 7;m++) if ((w2 & (1u << m)) && !(w2 & (1u << (m-1u)))) ok = false;
                if (ok && sec_enabled && !(w7 & 0x0008)) ok = false;            /* security is enabled */
                if (ok && sec_enabled && !(w21 & 0x1000)) ok = false;           /* trusted computing with security on */
                if (ok && !(w7 & 0x0001) && (w7 & 0x0006)) ok = false;          /* SMART off but its logs on */
                if (ok && (maxlba == 0 || maxlba >= factory_LBA)) ok = false;
                if (ok && dco_reduced) ok = false;                              /* DCO2:DCO2: set again is aborted */
                if (!ok) {
                    finish_at(now + overhead,0x04/*ABRT*/);
                    break;
                }
                dco_mdma = w1 & 0x0007u;
                dco_udma = w2 & 0x003Fu;
                dco_w7 = w7 & 0x7BFFu;
                dco_w21 = w21 & 0x3000u; /* bits 15:14 are reserved in the SET data */
                dco_maxlba = maxlba;
                dco_reduced = true;
                native_LBA = maxlba + 1u;
                LBA = native_LBA;
                hpa_nv_max = 0;
                sct_segment_init = false;
                if (!f_aam()) aam_enabled = false;
                if (!f_puis()) puis_enabled = false;
                if (!f_smart()) smart_enabled = false;
                if (!f_wrv()) wrv_enabled = false;
                if (!f_nvpm()) nvc_pm = false;
                if (!f_stream()) for (auto &st : streams) st.valid = false;
                finish_at(now + overhead);
            }
            else {
                set_max(true);
            }
            break;
        case 0xF1: case 0xF2: case 0xF4: case 0xF6: /* SECURITY ... */
            security_data_out();
            break;
        case 0x92: /* DOWNLOAD MICROCODE */
            download_microcode_done();
            break;
        case 0x5E: case 0x5F: /* TRUSTED SEND */
            finish_at(now + overhead,0x04/*ABRT*/);
            break;
        case 0xB6: /* NV Cache: ADD / REMOVE LBA(S) */
            nvc_data_done();
            break;
        case 0x50: /* FORMAT TRACK (ATA-1..3): the interleave table is vendor specific, the data stays */
            {
                const double t = media_access(cur_lba,media_spt,true,now + overhead) + rev_ms;
                finish_at(t);
            }
            break;
        case 0xE9: /* WRITE SAME (ATA-1): the sector is written over the range */
            fill_start(FILL_WRITE_SAME,cur_lba,cur_count,xbuf.data(),1.0,false);
            break;
        default:
            finish_at(now + overhead,0x04/*ABRT*/);
            break;
    }
}

/* ---- resets ---- */

void IDEATADevice::hardware_reset() {
    /* security: locked again if a user password is set, the attempt counter and freeze lock are reset */
    sec_locked = sec_enabled;
    sec_frozen = false;
    sec_attempts = 5;
    /* HPA: the last non-volatile maximum address */
    LBA = (hpa_nv_max != 0) ? hpa_nv_max : native_LBA;
    hpa_nv_set = false;
    /* volatile settings */
    for (auto &st : streams) st.valid = false;
    rd_stream_err.clear(); wr_stream_err.clear();
    rd_stream_err_count = wr_stream_err_count = 0;
    wrv_enabled = false;
    sct_wc_state = 1;
    sct_wc_reorder = 1;
    mwdma_sel = udma_sel = -1;
    pio_mode = -1;
    rel_irq_en = serv_irq_en = false;
    ucode.clear();
    ucode_next = 0;
    if (selftest_running) selftest_finish(0x20/*interrupted by a reset*/);
    if (fill_kind != FILL_NONE) {
        /* a reset stops a fill in progress; what is written stays written */
        PIC_RemoveSpecificEvents(IDE_ATA_FillStep,IDEEventPack(controller->interface_index,slave?1u:0u).get());
        if (fill_kind == FILL_SCT) sct_status = 0x0008;
        fill_kind = FILL_NONE;
        sct_ws_background = false;
    }

    /* Power-Up In Standby: the disk does not spin up by itself */
    if (puis_enabled) spin_down(PIC_FullIndex(),false);
}

/* ---- command history and error logging (SMART error logs) ---- */

uint32_t IDEATADevice::poweron_ms(double now) const {
    return (uint32_t)(uint64_t)(now - poweron_time);
}

uint16_t IDEATADevice::poweron_hours(double now) const {
    const double h = (now - poweron_time) / 3600000.0;
    return h >= 65535.0 ? 0xFFFFu : (uint16_t)h;
}

void IDEATADevice::record_command() {
    CmdRecord r;
    r.devctl = (uint8_t)((controller->hob ? 0x80u : 0u) | (controller->interrupt_enable ? 0u : 0x02u));
    r.feature = (uint16_t)((feature & 0xFFu) | ((unsigned int)hob_feature << 8u));
    r.count = (uint16_t)((count & 0xFFu) | ((unsigned int)hob_count << 8u));
    r.lba = (uint64_t)(lba[0] & 0xFFu) | ((uint64_t)(lba[1] & 0xFFu) << 8u) | ((uint64_t)(lba[2] & 0xFFu) << 16u) |
        ((uint64_t)hob_lba[0] << 24u) | ((uint64_t)hob_lba[1] << 32u) | ((uint64_t)hob_lba[2] << 40u);
    r.device = drivehead;
    r.command = command;
    r.ms = poweron_ms(PIC_FullIndex());
    for (unsigned int i=0;i < 4;i++) cmd_hist[i] = cmd_hist[i+1];
    cmd_hist[4] = r;
    if (cmd_hist_n < 5) cmd_hist_n++;
}

void IDEATADevice::log_error(uint8_t err) {
    ErrorEntry e;
    const double now = PIC_FullIndex();

    for (unsigned int i=0;i < 5;i++) e.cmds[i] = (i >= 5u - cmd_hist_n) ? cmd_hist[i] : CmdRecord();
    e.error = err;
    e.status = IDE_STATUS_DRIVE_READY|IDE_STATUS_ERROR;
    e.device = drivehead;
    e.count = (uint16_t)((count & 0xFFu) | ((unsigned int)hob_count << 8u));
    e.lba = (uint64_t)(lba[0] & 0xFFu) | ((uint64_t)(lba[1] & 0xFFu) << 8u) | ((uint64_t)(lba[2] & 0xFFu) << 16u) |
        ((uint64_t)hob_lba[0] << 24u) | ((uint64_t)hob_lba[1] << 32u) | ((uint64_t)hob_lba[2] << 40u);
    e.state = selftest_running ? 0x04 : (spinning ? 0x03 : 0x02);
    e.hours = poweron_hours(now);
    if (error_log.size() >= 20) error_log.erase(error_log.begin());
    error_log.push_back(e);
    if (error_count < 0xFFFFu) error_count++;
}

/* ---- temperature: the drive warms up while the disk spins and cools down when it is stopped ---- */

int IDEATADevice::current_temp(double now) {
    if (now > temp_t) {
        const double target = spinning ? 40.0 : 27.0;
        temp_c += (target - temp_c) * (1.0 - exp(-(now - temp_t) / 600000.0));
        temp_t = now;
    }

    const int t = (int)(temp_c + 0.5);
    if (t < temp_min) temp_min = t;
    if (t > temp_max) temp_max = t;
    if (t < temp_life_min) temp_life_min = t;
    if (t > temp_life_max) temp_life_max = t;

    const double iv = (double)temp_interval * 60000.0;
    if (now - temp_hist_t > iv * 128.0) temp_hist_t = now - iv * 128.0;
    while (now >= temp_hist_t + iv) {
        temp_hist_t += iv;
        temp_hist_idx = (temp_hist_idx + 1u) % 128u;
        temp_hist[temp_hist_idx] = (int8_t)t;
    }
    return t;
}

/* ---- SMART ---- */

static void smart_attr(uint8_t *&e,uint8_t id,uint16_t flags,uint8_t value,uint8_t worst,uint64_t raw) {
    e[0] = id;
    host_writew(e+1,flags);
    e[3] = value;
    e[4] = worst;
    for (unsigned int i=0;i < 6;i++) e[5+i] = (uint8_t)(raw >> (8u * i));
    e[11] = 0;
    e += 12;
}

static unsigned int ata_logged_unc(const std::map<uint64_t,uint8_t> &m) {
    unsigned int n = 0;
    for (const auto &u : m) if (u.second & 1u) n++;
    return n;
}

bool IDEATADevice::smart_threshold_exceeded() const {
    /* Current Pending Sector: too many uncorrectable sectors (WRITE UNCORRECTABLE with logging, bad WRITE LONG) */
    return ata_logged_unc(unc_sectors) >= 10u;
}

void IDEATADevice::smart_read_data(uint8_t *p) {
    const double now = PIC_FullIndex();
    const int temp = current_temp(now);
    const unsigned int pending = ata_logged_unc(unc_sectors);
    const uint8_t pend_val = pending >= 99u ? 1u : (uint8_t)(100u - pending);
    uint8_t *e = p + 2;

    selftest_update(now);
    memset(p,0,512);
    host_writew(p+0,0x0010);    /* attribute table revision */
    smart_attr(e,0x01,0x000F,100,100,error_count);                         /* Raw Read Error Rate */
    smart_attr(e,0x03,0x0003,100,100,(uint64_t)spinup_ms);                 /* Spin Up Time (ms) */
    smart_attr(e,0x04,0x0032,100,100,spinup_count);                        /* Start/Stop Count */
    smart_attr(e,0x05,0x0033,100,100,0);                                   /* Reallocated Sectors */
    smart_attr(e,0x07,0x000F,100,100,0);                                   /* Seek Error Rate */
    smart_attr(e,0x09,0x0032,100,100,poweron_hours(now));                  /* Power-On Hours */
    smart_attr(e,0x0A,0x0013,100,100,0);                                   /* Spin Retry Count */
    smart_attr(e,0x0C,0x0032,100,100,poweron_count);                       /* Power Cycle Count */
    smart_attr(e,0xC1,0x0032,100,100,unload_count);                        /* Load/Unload Cycle Count */
    smart_attr(e,0xC2,0x0022,(uint8_t)temp,(uint8_t)temp_max,              /* Temperature: current, min, max */
        (uint64_t)(uint8_t)temp | ((uint64_t)(uint8_t)temp_min << 16u) | ((uint64_t)(uint8_t)temp_max << 32u));
    smart_attr(e,0xC4,0x0032,100,100,0);                                   /* Reallocation Events */
    smart_attr(e,0xC5,0x0012,pend_val,pend_val,pending);                   /* Current Pending Sectors */
    smart_attr(e,0xC6,0x0010,pend_val,pend_val,pending);                   /* Off-line Uncorrectable */
    smart_attr(e,0xC7,0x003E,200,200,0);                                   /* UDMA CRC Errors */

    p[362] = smart_offline_status;
    p[363] = selftest_status;
    host_writew(p+364,(uint16_t)(erase_time_ms(false) / 1000.0 > 65535 ? 65535 : erase_time_ms(false) / 1000.0 + 1));
    p[367] = (uint8_t)(0x01/*execute off-line immediate*/ | 0x08/*off-line read scanning*/ |
        (f_selftest() ? 0x10 : 0) | (f_conveyance() ? 0x20 : 0) | (f_selective() ? 0x40 : 0));
    host_writew(p+368,0x0003);  /* saves data before power saving modes, attribute autosave */
    p[370] = f_errlog() ? 1 : 0;
    p[372] = 1;                 /* short self-test: about a minute */
    {
        const double ext_min = (60000.0 + erase_time_ms(false)) / 60000.0 + 1.0;
        if (ext_min >= 255.0) {
            p[373] = 0xFF;
            host_writew(p+375,(uint16_t)(ext_min > 65535.0 ? 65535.0 : ext_min));
        }
        else {
            p[373] = (uint8_t)ext_min;
            host_writew(p+375,(uint16_t)ext_min);
        }
    }
    p[374] = 2;                 /* conveyance self-test */
    uint8_t sum = 0;
    for (unsigned int i=0;i < 511;i++) sum += p[i];
    p[511] = (uint8_t)(0u - sum);
}

void IDEATADevice::smart_read_thresholds(uint8_t *p) {
    static const uint8_t th[][2] = {
        {0x01,16},{0x03,21},{0x04,0},{0x05,36},{0x07,30},{0x09,0},{0x0A,97},{0x0C,0},{0xC1,0},{0xC2,0},
        {0xC4,0},{0xC5,90},{0xC6,0},{0xC7,0}
    };
    memset(p,0,512);
    host_writew(p+0,0x0010);
    for (unsigned int i=0;i < sizeof(th)/sizeof(th[0]);i++) {
        p[2+i*12+0] = th[i][0];
        p[2+i*12+1] = th[i][1];
    }
    uint8_t sum = 0;
    for (unsigned int i=0;i < 511;i++) sum += p[i];
    p[511] = (uint8_t)(0u - sum);
}

/* self-test routines: the short and conveyance tests take about a minute, the extended and selective
 * tests read the whole disk. A test fails if it reads an uncorrectable sector. */
void IDEATADevice::selftest_start_cmd(uint8_t sub,bool captive,double now) {
    const unsigned int kind = sub & 0x7Fu;
    uint64_t first = 0,last = LBA ? LBA - 1u : 0u;
    double ms;

    if (kind == 1 || kind == 3) ms = 60000.0;
    else ms = 60000.0 + erase_time_ms(false);
    if (instant) ms = 1.0;

    selftest_will_fail = false;
    selftest_fail_lba = 0;
    if (kind == 4) {
        /* selective: only the test spans in the selective self-test log */
        uint64_t total = 0;
        for (unsigned int s=0;s < 5;s++) {
            const uint64_t a = host_readq(selective_log + 2 + s*16),b = host_readq(selective_log + 10 + s*16);
            if (a == 0 && b == 0) continue;
            total += (b >= a) ? (b - a + 1u) : 0u;
            for (const auto &u : unc_sectors) {
                if (u.first >= a && u.first <= b && !selftest_will_fail) {
                    selftest_will_fail = true;
                    selftest_fail_lba = u.first;
                }
            }
        }
        if (!instant) ms = 60000.0 + (double)total * sector_ms;
    }
    else if (kind == 2 && !unc_sectors.empty()) {
        /* the extended test reads every sector */
        const auto u = unc_sectors.lower_bound(first);
        if (u != unc_sectors.end() && u->first <= last) {
            selftest_will_fail = true;
            selftest_fail_lba = u->first;
        }
    }
    else if ((kind == 1 || kind == 3) && !unc_sectors.empty()) {
        /* the short tests read a sample of the disk, including the first sectors */
        const auto u = unc_sectors.begin();
        if (u->first < 65536u) {
            selftest_will_fail = true;
            selftest_fail_lba = u->first;
        }
    }

    selftest_sub = sub;
    selftest_running = true;
    selftest_start = now;
    selftest_end = now + ms;
    selftest_status = 0xF9;
    (void)captive;
}

void IDEATADevice::selftest_update(double now) {
    if (smart_offline_status == 0x03 && now >= offline_end) smart_offline_status = 0x82;
    if (!selftest_running) return;
    if (now >= selftest_end) {
        selftest_finish(selftest_will_fail ? 0x70/*read element failed*/ : 0x00);
        return;
    }
    const double left = (selftest_end - now) / (selftest_end - selftest_start);
    unsigned int pct = (unsigned int)(left * 10.0);
    if (pct > 9) pct = 9;
    selftest_status = (uint8_t)(0xF0u | pct);
}

void IDEATADevice::selftest_finish(uint8_t st) {
    SelfTestEntry e;
    e.sub = selftest_sub;
    e.status = st;
    e.hours = poweron_hours(PIC_FullIndex());
    e.checkpoint = 0;
    e.lba = (st == 0x70) ? selftest_fail_lba : 0;
    if (selftest_log.size() >= 21) selftest_log.erase(selftest_log.begin());
    selftest_log.push_back(e);
    selftest_running = false;
    selftest_status = st;
}

/* ---- logs ---- */

unsigned int IDEATADevice::log_blocks(uint8_t addr,bool gpl) {
    switch (addr) {
        case 0x00: return 1;
        case 0x01: return (!gpl && f_smart() && f_errlog()) ? 1 : 0;
        case 0x02: return (!gpl && f_smart() && f_errlog()) ? 4 : 0;
        case 0x03: return (gpl && f_errlog()) ? 5 : 0;
        case 0x04: return (gpl && ata_level() >= 8) ? 1 : 0;
        case 0x06: return (!gpl && f_smart() && f_selftest()) ? 1 : 0;
        case 0x07: return (gpl && f_selftest()) ? 1 : 0;
        case 0x09: return (!gpl && f_smart() && f_selective()) ? 1 : 0;
        case 0x10: return (gpl && f_ncq()) ? 1 : 0;
        case 0x21: case 0x22: return (gpl && f_stream()) ? 1 : 0;
        case 0xE0: return ata_level() >= 8 ? 1 : 0;
        case 0xE1: return ata_level() >= 8 ? 1 : 0;
        default:
            if (addr >= 0x80 && addr <= 0x9F) return 16;
            break;
    }
    return 0;
}

static void ata_checksum(uint8_t *p) {
    uint8_t sum = 0;
    for (unsigned int i=0;i < 511;i++) sum += p[i];
    p[511] = (uint8_t)(0u - sum);
}

static void ata_put48(uint8_t *p,uint64_t v) {
    for (unsigned int i=0;i < 6;i++) p[i] = (uint8_t)(v >> (8u * i));
}

bool IDEATADevice::make_log(uint8_t addr,bool gpl,std::vector<uint8_t> &out) {
    const unsigned int blocks = log_blocks(addr,gpl);
    if (blocks == 0) return false;

    out.assign((size_t)blocks * 512u,0);
    uint8_t *p = out.data();

    switch (addr) {
        case 0x00: /* log directory */
            host_writew(p+0,0x0001);
            for (unsigned int a=1;a < 256;a++) {
                const unsigned int n = log_blocks((uint8_t)a,gpl);
                if (gpl) host_writew(p+a*2,(uint16_t)n);
                else p[a*2] = (uint8_t)n;
            }
            break;
        case 0x10: /* NCQ command error log */
            memcpy(p,ncq_error_log,512);
            ata_checksum(p);
            break;
        case 0x01: /* summary SMART error log: the last five errors */
        case 0x02: /* comprehensive SMART error log: 28-bit, five per block */
            {
                const unsigned int cap = (addr == 0x01) ? 5u : 20u;
                const size_t n = error_log.size();
                const size_t first = n > cap ? n - cap : 0;
                p[0] = 0x01;
                for (size_t i=first;i < n;i++) {
                    const size_t slot = (i - first) % cap;
                    uint8_t *b = p + (slot / 5u) * 512u;
                    uint8_t *s = b + 2 + (slot % 5u) * 90u;
                    const ErrorEntry &e = error_log[i];
                    for (unsigned int c=0;c < 5;c++) {
                        uint8_t *cd = s + c*12u;
                        const CmdRecord &r = e.cmds[c];
                        if (r.command == 0 && r.ms == 0) continue;
                        cd[0] = r.devctl; cd[1] = (uint8_t)r.feature; cd[2] = (uint8_t)r.count;
                        cd[3] = (uint8_t)r.lba; cd[4] = (uint8_t)(r.lba >> 8u); cd[5] = (uint8_t)(r.lba >> 16u);
                        cd[6] = r.device; cd[7] = r.command;
                        host_writed(cd+8,r.ms);
                    }
                    uint8_t *ed = s + 60;
                    ed[1] = e.error; ed[2] = (uint8_t)e.count;
                    ed[3] = (uint8_t)e.lba; ed[4] = (uint8_t)(e.lba >> 8u); ed[5] = (uint8_t)(e.lba >> 16u);
                    ed[6] = e.device; ed[7] = e.status;
                    ed[27] = e.state;
                    host_writew(ed+28,e.hours);
                }
                if (n != 0) p[1] = (uint8_t)(((n - 1u) % cap) + 1u);
                host_writew(p+452,(uint16_t)error_count);
                for (unsigned int b=0;b < blocks;b++) ata_checksum(p + b*512u);
            }
            break;
        case 0x03: /* extended comprehensive SMART error log: 48-bit, four per block */
            {
                const unsigned int cap = 20u;
                const size_t n = error_log.size();
                const size_t first = n > cap ? n - cap : 0;
                p[0] = 0x01;
                for (size_t i=first;i < n;i++) {
                    const size_t slot = (i - first) % cap;
                    uint8_t *b = p + (slot / 4u) * 512u;
                    uint8_t *s = b + 4 + (slot % 4u) * 124u;
                    const ErrorEntry &e = error_log[i];
                    for (unsigned int c=0;c < 5;c++) {
                        uint8_t *cd = s + c*18u;
                        const CmdRecord &r = e.cmds[c];
                        if (r.command == 0 && r.ms == 0) continue;
                        cd[0] = r.devctl; host_writew(cd+1,r.feature); host_writew(cd+3,r.count);
                        ata_put48(cd+5,r.lba);
                        cd[11] = r.device; cd[12] = r.command;
                        host_writed(cd+14,r.ms);
                    }
                    uint8_t *ed = s + 90;
                    ed[1] = e.error; host_writew(ed+2,e.count);
                    ata_put48(ed+4,e.lba);
                    ed[10] = e.device; ed[11] = e.status;
                    ed[31] = e.state;
                    host_writew(ed+32,e.hours);
                }
                if (n != 0) host_writew(p+2,(uint16_t)(((n - 1u) % cap) + 1u));
                host_writew(p+500,(uint16_t)error_count);
                for (unsigned int b=0;b < blocks;b++) ata_checksum(p + b*512u);
            }
            break;
        case 0x04: /* device statistics, general statistics page */
            host_writew(p+0,0x0001);
            host_writeq(p+8,0x8000000000000000ull | poweron_count);
            break;
        case 0x06: /* SMART self-test log: 21 entries */
            {
                host_writew(p+0,0x0001);
                const size_t n = selftest_log.size();
                for (size_t i=0;i < n;i++) {
                    uint8_t *d = p + 2 + i*24u;
                    const SelfTestEntry &e = selftest_log[i];
                    d[0] = e.sub; d[1] = e.status; host_writew(d+2,e.hours); d[4] = e.checkpoint;
                    host_writed(d+5,(uint32_t)(e.lba & 0x0FFFFFFFu));
                }
                if (n != 0) p[508] = (uint8_t)n;
                ata_checksum(p);
            }
            break;
        case 0x07: /* extended SMART self-test log: 19 entries per block */
            {
                p[0] = 0x01;
                const size_t n = selftest_log.size() > 19u ? 19u : selftest_log.size();
                const size_t first = selftest_log.size() - n;
                for (size_t i=0;i < n;i++) {
                    uint8_t *d = p + 4 + i*26u;
                    const SelfTestEntry &e = selftest_log[first + i];
                    d[0] = e.sub; d[1] = e.status; host_writew(d+2,e.hours); d[4] = e.checkpoint;
                    ata_put48(d+5,e.lba);
                }
                if (n != 0) host_writew(p+2,(uint16_t)n);
                ata_checksum(p);
            }
            break;
        case 0x09: /* selective self-test log */
            memcpy(p,selective_log,512);
            if (host_readw(p) == 0) host_writew(p,0x0001);
            ata_checksum(p);
            break;
        case 0x21: /* write stream error log */
        case 0x22: /* read stream error log: reading the log clears it */
            {
                std::vector<StreamErr> &l = (addr == 0x22) ? rd_stream_err : wr_stream_err;
                uint16_t &cnt = (addr == 0x22) ? rd_stream_err_count : wr_stream_err_count;
                p[0] = 0x02;
                for (size_t i=0;i < l.size() && i < 31u;i++) {
                    uint8_t *d = p + 16 + i*16u;
                    host_writew(d+0,l[i].feature); d[2] = l[i].status; d[3] = l[i].error;
                    ata_put48(d+4,l[i].lba); host_writew(d+12,l[i].count);
                }
                if (!l.empty()) p[1] = (uint8_t)(l.size() > 31u ? 31u : l.size());
                host_writew(p+2,cnt);
                l.clear();
                cnt = 0;
            }
            break;
        case 0xE0: /* SCT status */
            sct_status_page(p);
            break;
        case 0xE1: /* SCT data transfer: see sct_e1_read() */
            break;
        default:
            if (addr >= 0x80 && addr <= 0x9F) {
                auto i = host_logs.find(addr);
                if (i != host_logs.end()) memcpy(p,i->second.data(),out.size());
            }
            break;
    }

    return true;
}

/* READ LOG (DMA) EXT, SMART READ LOG: offset and count in 512-byte blocks */
void IDEATADevice::read_log(bool gpl,uint8_t addr,unsigned int offset,unsigned int cnt) {
    const double now = PIC_FullIndex();
    const double overhead = instant ? 0.00001 : IDE_HD_COMMAND_MS;
    std::vector<uint8_t> l;

    if (cnt == 0) {
        abort_with_error(0x04/*ABRT*/);
        return;
    }
    if (addr == 0xE1) {
        if (ata_level() < 8 || !sct_e1_read(xbuf,cnt)) {
            abort_with_error(0x04/*ABRT*/);
            return;
        }
        buf_data_in(now + overhead);
        return;
    }
    if (!make_log(addr,gpl,l) || ((size_t)offset + cnt) * 512u > l.size()) {
        abort_with_error(0x04/*ABRT*/);
        return;
    }
    xbuf.assign(l.begin() + (size_t)offset * 512u,l.begin() + ((size_t)offset + cnt) * 512u);
    buf_data_in(now + overhead);
}

void IDEATADevice::write_log_done(bool gpl,uint8_t addr,unsigned int offset) {
    const double now = PIC_FullIndex();
    const double overhead = instant ? 0.00001 : IDE_HD_COMMAND_MS;
    const unsigned int cnt = (unsigned int)(xbuf.size() / 512u);

    if (addr >= 0x80 && addr <= 0x9F) {
        if ((size_t)offset + cnt > 16u) {
            finish_at(now + overhead,0x04/*ABRT*/);
            return;
        }
        auto &v = host_logs[addr];
        if (v.size() != 16u * 512u) v.assign(16u * 512u,0);
        memcpy(v.data() + (size_t)offset * 512u,xbuf.data(),xbuf.size());
        finish_at(now + overhead);
        return;
    }
    if (addr == 0x09 && !gpl && log_blocks(0x09,false) != 0 && cnt == 1) {
        memcpy(selective_log,xbuf.data(),512);
        finish_at(now + overhead);
        return;
    }
    if (addr == 0xE0 && cnt == 1 && offset == 0 && ata_level() >= 8) {
        sct_command(xbuf.data());
        return;
    }
    if (addr == 0xE1 && ata_level() >= 8) {
        if (!sct_e1_write(xbuf.data(),cnt)) finish_at(now + overhead,0x04/*ABRT*/);
        return;
    }
    /* read only or unsupported log */
    finish_at(now + overhead,0x04/*ABRT*/);
}

/* ---- SCT Command Transport ---- */

bool IDEATADevice::write_cache_on() const {
    if (sct_wc_state == 2) return true;
    if (sct_wc_state == 3) return false;
    return write_cache;
}

void IDEATADevice::sct_status_page(uint8_t *p) {
    const double now = PIC_FullIndex();
    const int temp = current_temp(now);

    memset(p,0,512);
    host_writew(p+0,0x0002);
    host_writew(p+2,0x0001);
    host_writew(p+4,0x0001);
    host_writed(p+6,sct_segment_init ? 1u : 0u);
    if (sct_ws_background) p[10] = 5;
    else if (selftest_running) p[10] = 3;
    else if (smart_offline_status == 0x03) p[10] = 4;
    else if (power == PWR_SLEEP) p[10] = 2;
    else if (!spinning) p[10] = 1;
    host_writew(p+14,(sct_ws_background && fill_kind == FILL_SCT) ? 0xFFFFu : sct_status);
    host_writew(p+16,sct_action);
    host_writew(p+18,sct_function);
    if (sct_ws_background && fill_kind == FILL_SCT) host_writeq(p+40,fill_lba);
    p[200] = (uint8_t)(int8_t)temp;
    p[201] = (uint8_t)(int8_t)temp_min;
    p[202] = (uint8_t)(int8_t)temp_max;
    p[203] = (uint8_t)(int8_t)temp_life_min;
    p[204] = (uint8_t)(int8_t)temp_life_max;
}

/* a background Write Same ends when another command comes in: what is written stays written */
void IDEATADevice::sct_write_same_stop(double now) {
    (void)now;
    if (!sct_ws_background || fill_kind != FILL_SCT) return;
    PIC_RemoveSpecificEvents(IDE_ATA_FillStep,IDEEventPack(controller->interface_index,slave?1u:0u).get());
    fill_kind = FILL_NONE;
    sct_ws_background = false;
    sct_status = 0x0008; /* aborted by an interrupting host command */
}

/* ---- long fills in 1ms steps ---- */

void IDEATADevice::fill_start(int kind,uint64_t l,uint64_t n,const uint8_t *data,double rate,bool background) {
    const unsigned int pk = IDEEventPack(controller->interface_index,slave?1u:0u).get();

    fill_kind = (decltype(fill_kind))kind;
    fill_lba = l;
    fill_left = n;
    fill_done = 0;
    memcpy(fill_data,data,512);
    fill_rate = rate;
    fill_background = background;
    if (background) {
        command_ok();
    }
    else {
        xk = XK_NONE;
        state = IDE_DEV_BUSY;
        status = IDE_STATUS_BUSY;
    }
    PIC_RemoveSpecificEvents(IDE_ATA_FillStep,pk);
    PIC_AddEvent(IDE_ATA_FillStep,(instant ? 0.01 : 1.0) + (spinning ? 0.0 : spinup_ms),pk);
    if (!spinning && !instant) spin_up(PIC_FullIndex());
}

void IDEATADevice::fill_step() {
    const unsigned int pk = IDEEventPack(controller->interface_index,slave?1u:0u).get();
    imageDisk *disk = getBIOSdisk();

    /* the sectors the drive writes in 1ms */
    uint64_t n;
    if (instant || sector_ms <= 0) n = 8192;
    else n = (uint64_t)(1.0 / (sector_ms * fill_rate));
    if (n == 0) n = 1;
    if (n > fill_left) n = fill_left;

    for (uint64_t i=0;i < n;i++) {
        if (disk == NULL || fill_lba >= LBA + (fill_kind == FILL_ERASE ? native_LBA - LBA : 0) ||
            disk->Write_AbsoluteSector((uint32_t)fill_lba,fill_data) != Int13Status::NoError) {
            fill_end(false);
            return;
        }
        fill_lba++;
        fill_done++;
    }
    fill_left -= n;
    sectors_written(fill_lba - n,n);
    head_cyl = (fill_lba / media_spt) / media_heads;
    ra_valid = false;
    last_activity = PIC_FullIndex();

    if (fill_left == 0) fill_end(true);
    else PIC_AddEvent(IDE_ATA_FillStep,instant ? 0.01 : 1.0,pk);
}

void IDEATADevice::fill_end(bool ok) {
    const int kind = fill_kind;
    fill_kind = FILL_NONE;

    switch (kind) {
        case FILL_ERASE:
            LOG_MSG("IDE: SECURITY ERASE UNIT %s (%llu sectors)",ok ? "done" : "failed",(unsigned long long)fill_done);
            if (ok) {
                unc_sectors.clear();
                nvc_pinned.clear();
                sec_enabled = false;
                sec_locked = false;
                sec_maxlevel = false;
                memset(sec_user_pw,0,32);
                command_ok();
            }
            else {
                abort_with_error(0x04/*ABRT*/);
            }
            break;
        case FILL_WRITE_SAME:
            cur_lba = fill_lba;
            cur_count = (uint32_t)fill_left;
            if (ok) {
                update_address_registers(cur_lba - 1u);
                count = 0;
                command_ok();
            }
            else {
                sector_error(0x10/*IDNF*/);
            }
            break;
        case FILL_SCT:
            sct_status = ok ? 0x0000 : 0x0009;
            if (ok && sct_lba == 0 && fill_done == LBA) sct_segment_init = true;
            if (sct_ws_background) {
                sct_ws_background = false;
            }
            else {
                /* foreground: the WRITE LOG command that started it completes now */
                if (ok) command_ok();
                else abort_with_error(0x04/*ABRT*/);
            }
            break;
        default:
            break;
    }
}

static void IDE_ATA_FillStep(Bitu pk) {
    IDEEventPack ep(pk);
    IDEController *ctrl = GetIDEController(ep.interface());
    if (ctrl == NULL) return;
    IDEDevice *dev = ctrl->device[ep.device()];
    if (dev == NULL || dev->type != IDE_TYPE_HDD) return;
    IDEATADevice *ata = static_cast<IDEATADevice*>(dev);
    if (ata->fill_kind != IDEATADevice::FILL_NONE) ata->fill_step();
}

void IDEATADevice::sct_command(const uint8_t *key) {
    const double now = PIC_FullIndex();
    const double overhead = instant ? 0.00001 : IDE_HD_COMMAND_MS;
    const uint16_t action = host_readw(key+0),function = host_readw(key+2);
    uint16_t ext = 0x0000;

    sct_action = action;
    sct_function = function;
    sct_xfer = SCT_XFER_NONE;

    auto fail = [&](uint16_t code,uint8_t err) {
        sct_status = code;
        count = code & 0xFFu;
        lba[0] = code >> 8u;
        finish_at(now + overhead,err);
    };

    if (sec_locked) {
        fail(0x0012,0x04);
        return;
    }

    switch (action) {
        case 0x0001: /* Read/Write Long */
            {
                const uint64_t l = host_readq(key+4);
                if (function != 1 && function != 2) { fail(0x000A,0x04); return; }
                if (l >= LBA) { fail(0x0002,0x10/*IDNF*/); return; }
                sct_lba = l;
                sct_xfer = (function == 1) ? SCT_XFER_READ_LONG : SCT_XFER_WRITE_LONG;
                count = ecc_bytes & 0xFFu;
                lba[0] = (ecc_bytes >> 8u) & 0xFFu;
                lba[1] = 0x02; lba[2] = 0x00;
            }
            break;
        case 0x0002: /* Write Same */
            {
                uint64_t start = host_readq(key+4),cnt = host_readq(key+12);
                if (function != 0x0001 && function != 0x0002 && function != 0x0101 && function != 0x0102) {
                    fail(0x0001,0x04);
                    return;
                }
                if (cnt == 0) {
                    if (start >= LBA) { fail(0x0002,0x04); return; }
                    cnt = LBA - start;
                }
                if (start >= LBA || start + cnt > LBA) { fail(0x0002,0x04); return; }
                sct_lba = start;
                sct_count = cnt;
                sct_pattern = host_readd(key+20);
                sct_ws_block = (function == 0x0002 || function == 0x0102);
                lba[1] = 0x01; lba[2] = 0x00;
                if (sct_ws_block) {
                    /* the data block follows on log E1h */
                    sct_xfer = SCT_XFER_WRITE_SAME;
                    sct_ws_background = (function == 0x0002);
                    sct_status = 0;
                    finish_at(now + overhead);
                    return;
                }
                {
                    uint8_t blk[512];
                    for (unsigned int i=0;i < 512;i += 4) host_writed(blk+i,sct_pattern);
                    sct_ws_background = (function == 0x0001);
                    sct_status = sct_ws_background ? 0xFFFF : 0x0000;
                    fill_start(FILL_SCT,start,cnt,blk,1.0,sct_ws_background);
                }
            }
            return;
        case 0x0003: /* Error Recovery Control */
            {
                const uint16_t sel = host_readw(key+4),val = host_readw(key+6);
                if (function != 1 && function != 2) { fail(0x0004,0x04); return; }
                if (sel != 1 && sel != 2) { fail(0x0005,0x04); return; }
                uint16_t &t = (sel == 1) ? sct_erc_read : sct_erc_write;
                if (function == 1) t = val;
                else { count = t & 0xFFu; lba[0] = t >> 8u; }
            }
            break;
        case 0x0004: /* Feature Control */
            {
                const uint16_t code = host_readw(key+4),st = host_readw(key+6);
                uint16_t *f = NULL;
                if (code == 1) f = &sct_wc_state;
                else if (code == 2) f = &sct_wc_reorder;
                else if (code == 3) f = &temp_interval;
                else { fail(0x000D,0x04); return; }
                if (function == 1) {
                    if ((code == 1 && (st < 1 || st > 3)) || (code == 2 && (st < 1 || st > 2)) || (code == 3 && st == 0)) {
                        fail(0x000E,0x04);
                        return;
                    }
                    *f = st;
                    if (code == 3) {
                        /* the history is cleared */
                        for (auto &h : temp_hist) h = (int8_t)0x80;
                        temp_hist_idx = 0;
                        temp_hist[0] = (int8_t)current_temp(now);
                        temp_hist_t = now;
                    }
                }
                else if (function == 2) { count = *f & 0xFFu; lba[0] = *f >> 8u; }
                else if (function == 3) { count = 0x01; lba[0] = 0x00; /* preserving across power cycles is supported */ }
                else { fail(0x000C,0x04); return; }
            }
            break;
        case 0x0005: /* Data Tables */
            if (function != 1) { fail(0x0001,0x04); return; }
            if (host_readw(key+4) != 0x0002) { fail(0x0011,0x04); return; }
            sct_xfer = SCT_XFER_TABLE;
            lba[1] = 0x01; lba[2] = 0x00;
            break;
        default:
            fail(0x0010,0x04);
            return;
    }

    sct_status = ext;
    finish_at(now + overhead);
}

bool IDEATADevice::sct_e1_read(std::vector<uint8_t> &out,unsigned int cnt) {
    if (sct_xfer == SCT_XFER_READ_LONG) {
        if (cnt != 2) return false;
        out.assign(1024,0);
        imageDisk *disk = getBIOSdisk();
        if (disk == NULL || disk->Read_AbsoluteSector((uint32_t)sct_lba,out.data()) != Int13Status::NoError) return false;
        sector_ecc(out.data(),out.data() + 512);
        if (unc_sectors.count(sct_lba)) out[512] ^= 0xFF; /* the stored ECC does not match */
        return true;
    }
    if (sct_xfer == SCT_XFER_TABLE) {
        if (cnt != 1) return false;
        out.assign(512,0);
        uint8_t *p = out.data();
        current_temp(PIC_FullIndex());
        host_writew(p+0,0x0002);
        host_writew(p+2,1);             /* sampled every minute */
        host_writew(p+4,temp_interval);
        p[6] = 55; p[7] = 60;           /* max operating, over limit */
        p[8] = 5; p[9] = 0;             /* min operating, under limit */
        host_writew(p+30,128);
        host_writew(p+32,(uint16_t)temp_hist_idx);
        for (unsigned int i=0;i < 128;i++) p[34+i] = (uint8_t)temp_hist[i];
        return true;
    }
    return false;
}

bool IDEATADevice::sct_e1_write(const uint8_t *data,unsigned int cnt) {
    const double now = PIC_FullIndex();
    const double overhead = instant ? 0.00001 : IDE_HD_COMMAND_MS;

    if (sct_xfer == SCT_XFER_WRITE_LONG) {
        if (cnt != 2) return false;
        imageDisk *disk = getBIOSdisk();
        if (disk == NULL || disk->Write_AbsoluteSector((uint32_t)sct_lba,data) != Int13Status::NoError) return false;
        uint8_t ecc[64];
        sector_ecc(data,ecc);
        sectors_written(sct_lba,1);
        if (memcmp(ecc,data+512,ecc_bytes) != 0) unc_sectors[sct_lba] = 1; /* bad ECC: the sector reads back uncorrectable */
        sct_xfer = SCT_XFER_NONE;
        finish_at(media_access(sct_lba,1,true,now + overhead));
        return true;
    }
    if (sct_xfer == SCT_XFER_WRITE_SAME) {
        if (cnt != 1) return false;
        memcpy(sct_ws_data,data,512);
        sct_xfer = SCT_XFER_NONE;
        (void)now; (void)overhead;
        if (sct_ws_background) sct_status = 0xFFFF;
        fill_start(FILL_SCT,sct_lba,sct_count,sct_ws_data,1.0,sct_ws_background);
        return true;
    }
    return false;
}

void IDEATADevice::sectors_written(uint64_t l,uint64_t n) {
    if (n == 0) return;
    sct_segment_init = false;
    if (!unc_sectors.empty()) {
        auto i = unc_sectors.lower_bound(l);
        while (i != unc_sectors.end() && i->first < l + n) i = unc_sectors.erase(i);
    }
}

/* the vendor specific bytes of READ/WRITE LONG: a CRC of the sector data */
void IDEATADevice::sector_ecc(const uint8_t *data,uint8_t *ecc) const {
    uint32_t crc = 0xFFFFFFFFu;
    for (unsigned int i=0;i < 512;i++) {
        crc ^= data[i];
        for (unsigned int b=0;b < 8;b++) crc = (crc >> 1u) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    for (unsigned int i=0;i < ecc_bytes && i < 64;i++) {
        ecc[i] = (uint8_t)(crc >> (8u * (i & 3u)));
        if ((i & 3u) == 3u) crc = crc * 1103515245u + 12345u;
    }
}

/* ---- Host Protected Area ---- */

/* SET MAX ADDRESS (EXT), right after READ NATIVE MAX ADDRESS (EXT) */
void IDEATADevice::set_max_address(bool ext) {
    uint64_t newmax;

    if (setmax_state == SM_LOCKED || setmax_state == SM_FROZEN || !(drivehead & 0x40)) {
        abort_with_error(0x04/*ABRT*/);
        return;
    }
    if (ext) {
        newmax = (uint64_t)(lba[0] & 0xFFu) | ((uint64_t)(lba[1] & 0xFFu) << 8u) | ((uint64_t)(lba[2] & 0xFFu) << 16u) |
            ((uint64_t)hob_lba[0] << 24u) | ((uint64_t)hob_lba[1] << 32u) | ((uint64_t)hob_lba[2] << 40u);
    }
    else {
        newmax = (uint64_t)(lba[0] & 0xFFu) | ((uint64_t)(lba[1] & 0xFFu) << 8u) | ((uint64_t)(lba[2] & 0xFFu) << 16u) |
            ((uint64_t)(drivehead & 0x0Fu) << 24u);
    }
    if (newmax >= native_LBA || (LBA < native_LBA && hpa_by_ext != ext)) {
        abort_with_error(0x04/*ABRT*/);
        return;
    }
    const bool nonvolatile = (count & 1u) != 0; /* Volatile_Value: the address stays after a hardware reset */
    if (nonvolatile && hpa_nv_set) {
        abort_with_error(0x10/*IDNF: second non-volatile SET MAX since the reset*/);
        return;
    }
    LBA = newmax + 1u;
    hpa_by_ext = ext;
    if (nonvolatile) {
        hpa_nv_max = (LBA == native_LBA) ? 0 : LBA;
        hpa_nv_set = true;
    }
    sct_segment_init = false;
    cmd_ext = ext;
    cmd_lba = true;
    update_address_registers(newmax);
    command_ok();
}

/* SET MAX security extensions (Feature 01h-04h) */
void IDEATADevice::set_max(bool data_received) {
    const double now = PIC_FullIndex();
    const double overhead = instant ? 0.00001 : IDE_HD_COMMAND_MS;

    if (!data_received) {
        /* the command has just been written. The security extensions are new in ATA/ATAPI-5. */
        if (ata_level() < 5) {
            abort_with_error(0x04/*ABRT*/);
            return;
        }
        switch (feature & 0xFFu) {
            case 0x01: /* SET MAX SET PASSWORD */
            case 0x03: /* SET MAX UNLOCK */
                if (setmax_state == SM_FROZEN || ((feature & 0xFFu) == 0x01 && setmax_state == SM_LOCKED) ||
                    ((feature & 0xFFu) == 0x03 && (setmax_state != SM_LOCKED || setmax_unlock_count == 0))) {
                    abort_with_error(0x04/*ABRT*/);
                    return;
                }
                buf_data_out(512);
                return;
            case 0x02: /* SET MAX LOCK */
                if (setmax_state == SM_INACTIVE || setmax_state == SM_FROZEN) {
                    abort_with_error(0x04/*ABRT*/);
                    return;
                }
                setmax_state = SM_LOCKED;
                setmax_unlock_count = 5;
                command_ok();
                return;
            case 0x04: /* SET MAX FREEZE LOCK */
                if (setmax_state == SM_INACTIVE || setmax_state == SM_FROZEN) {
                    abort_with_error(0x04/*ABRT*/);
                    return;
                }
                setmax_state = SM_FROZEN;
                command_ok();
                return;
            default:
                abort_with_error(0x04/*ABRT*/);
                return;
        }
    }

    /* the password has been received */
    const uint8_t *pw = xbuf.data() + 2;
    if ((feature & 0xFFu) == 0x01) {
        memcpy(setmax_pw,pw,32);
        setmax_state = SM_UNLOCKED;
        finish_at(now + overhead);
    }
    else if (memcmp(setmax_pw,pw,32) == 0) {
        setmax_state = SM_UNLOCKED;
        finish_at(now + overhead);
    }
    else {
        if (setmax_unlock_count > 0) setmax_unlock_count--;
        finish_at(now + overhead,0x04/*ABRT*/);
    }
}

/* ---- Security ---- */

/* commands aborted while the device is locked (ATA8-ACS table 8) */
bool IDEATADevice::security_blocks(uint8_t c) const {
    switch (c) {
        case 0x00: case 0x08: case 0x10: case 0x11: case 0x12: case 0x13: case 0x14: case 0x15: case 0x16:
        case 0x17: case 0x18: case 0x19: case 0x1A: case 0x1B: case 0x1C: case 0x1D: case 0x1E: case 0x1F:
        case 0x27: case 0x2F: case 0x47: case 0x70: case 0x71: case 0x72: case 0x73: case 0x74: case 0x75:
        case 0x76: case 0x77: case 0x78: case 0x79: case 0x7A: case 0x7B: case 0x7C: case 0x7D: case 0x7E:
        case 0x7F: case 0x90: case 0x91: case 0x92: case 0x94: case 0x95: case 0x96: case 0x97: case 0x98:
        case 0x99: case 0xB0: case 0xC6: case 0xE0: case 0xE1: case 0xE2: case 0xE3: case 0xE4: case 0xE5:
        case 0xE6: case 0xE8: case 0xEC: case 0xEF: case 0xF2: case 0xF3: case 0xF4: case 0xF8:
            return false;
        default:
            break;
    }
    return true;
}

bool IDEATADevice::sec_password_ok(const uint8_t *d,bool for_erase) {
    const bool master = (host_readw(d) & 1u) != 0;
    const uint8_t *pw = d + 2;

    if (!sec_enabled && !master) return false;
    if (master) {
        if (sec_enabled && sec_maxlevel && !for_erase) return false;
        return memcmp(pw,sec_master_pw,32) == 0;
    }
    return memcmp(pw,sec_user_pw,32) == 0;
}

/* estimated time to write the whole disk */
double IDEATADevice::erase_time_ms(bool enhanced) const {
    const double per = sector_ms > 0 ? sector_ms : (rev_ms / 63.0);
    return (double)native_LBA * per * (enhanced ? 2.0 : 1.0) + 1000.0;
}

void IDEATADevice::security_data_out() {
    const double now = PIC_FullIndex();
    const double overhead = instant ? 0.00001 : IDE_HD_COMMAND_MS;
    const uint8_t *d = xbuf.data();
    const uint16_t ctl = host_readw(d);

    switch (command) {
        case 0xF1: /* SECURITY SET PASSWORD */
            if (ctl & 1u) {
                const uint16_t id = host_readw(d + 34);
                if (id == 0x0000 || id == 0xFFFF) {
                    /* an invalid identifier: the old one stays */
                    finish_at(now + overhead,0x04/*ABRT*/);
                    return;
                }
                memcpy(sec_master_pw,d+2,32);
                sec_master_id = id;
            }
            else {
                memcpy(sec_user_pw,d+2,32);
                sec_enabled = true;
                sec_maxlevel = (ctl & 0x0100u) != 0;
            }
            finish_at(now + overhead);
            return;
        case 0xF2: /* SECURITY UNLOCK */
            if (!sec_enabled && !(ctl & 1u)) {
                finish_at(now + overhead,0x04/*ABRT*/);
                return;
            }
            if ((ctl & 1u) && sec_enabled && sec_maxlevel) {
                finish_at(now + overhead,0x04/*ABRT*/);
                return;
            }
            if (!sec_password_ok(d,false)) {
                if (sec_locked && sec_attempts > 0) sec_attempts--;
                finish_at(now + overhead,0x04/*ABRT*/);
                return;
            }
            sec_locked = false;
            finish_at(now + overhead);
            return;
        case 0xF4: /* SECURITY ERASE UNIT */
            {
                const bool enhanced = (ctl & 2u) != 0;
                if (!sec_password_ok(d,true)) {
                    finish_at(now + overhead,0x04/*ABRT*/);
                    return;
                }
                /* every user data sector (up to the native max address) is written with zeroes, at the
                 * rate of the drive, while the command is in progress */
                const uint8_t zero[512] = {};
                LOG_MSG("IDE: SECURITY ERASE UNIT (%s): erasing the disk image (%llu sectors)",
                    enhanced ? "enhanced" : "normal",(unsigned long long)native_LBA);
                (void)now; (void)overhead;
                fill_start(FILL_ERASE,0,native_LBA,zero,enhanced ? 2.0 : 1.0,false);
            }
            return;
        case 0xF6: /* SECURITY DISABLE PASSWORD */
            if (!sec_enabled && !(ctl & 1u)) {
                finish_at(now + overhead,0x04/*ABRT*/);
                return;
            }
            if (!sec_password_ok(d,false)) {
                finish_at(now + overhead,0x04/*ABRT*/);
                return;
            }
            memset(sec_user_pw,0,32);
            sec_enabled = false;
            sec_maxlevel = false;
            finish_at(now + overhead);
            return;
        default:
            finish_at(now + overhead,0x04/*ABRT*/);
            return;
    }
}

/* ---- DOWNLOAD MICROCODE ----
 * The drive accepts only its own microcode: an image that starts with "DBXATAUC", then the length of
 * the image (32-bit) and the new firmware revision (8 characters). Mode 07h takes the image in one
 * command, mode 03h in segments with offsets. The new firmware revision shows in IDENTIFY DEVICE. */
void IDEATADevice::download_microcode_done() {
    const double now = PIC_FullIndex();
    const double overhead = instant ? 0.00001 : IDE_HD_COMMAND_MS;
    const uint8_t mode = (uint8_t)(feature & 0xFFu);

    if (mode == 0x03) {
        const uint32_t offset = (uint32_t)(lba[1] & 0xFFu) | ((uint32_t)(lba[2] & 0xFFu) << 8u);
        if (offset == 0) {
            ucode.clear();
            ucode_next = 0;
        }
        if (offset != ucode_next) {
            ucode.clear();
            ucode_next = 0;
            finish_at(now + overhead,0x04/*ABRT*/);
            return;
        }
        ucode.insert(ucode.end(),xbuf.begin(),xbuf.end());
        ucode_next += (uint32_t)(xbuf.size() / 512u);
    }
    else {
        ucode = xbuf;
    }

    if (ucode.size() >= 12 && memcmp(ucode.data(),"DBXATAUC",8) != 0) {
        ucode.clear();
        ucode_next = 0;
        finish_at(now + overhead,0x04/*ABRT: not microcode for this drive*/);
        return;
    }
    const uint32_t total = ucode.size() >= 12 ? host_readd(ucode.data() + 8) : 0xFFFFFFFFu;
    if (ucode.size() < 20 || ucode.size() < total) {
        if (mode != 0x03) {
            ucode.clear();
            finish_at(now + overhead,0x04/*ABRT*/);
            return;
        }
        count = 0x01; /* more segments expected */
        finish_at(now + overhead);
        return;
    }

    id_firmware_rev.assign((const char*)ucode.data() + 12,8);
    while (!id_firmware_rev.empty() && (id_firmware_rev.back() == ' ' || id_firmware_rev.back() == 0)) id_firmware_rev.pop_back();
    LOG_MSG("IDE: DOWNLOAD MICROCODE: new firmware revision '%s'",id_firmware_rev.c_str());
    ucode.clear();
    ucode_next = 0;
    count = (mode == 0x03) ? 0x02 : 0x00; /* the new microcode is in use */
    finish_at(now + overhead + (instant ? 0.0 : 500.0));
}

/* ---- NV Cache: a flash cache of pinned sectors that are read and written without the disk ---- */

static void ata_range_add(std::map<uint64_t,uint64_t> &m,uint64_t a,uint64_t n) {
    if (n == 0) return;
    uint64_t b = a + n;
    auto i = m.upper_bound(a);
    if (i != m.begin()) {
        auto p = std::prev(i);
        if (p->first + p->second >= a) {
            a = p->first;
            if (p->first + p->second > b) b = p->first + p->second;
            i = m.erase(p);
        }
    }
    while (i != m.end() && i->first <= b) {
        if (i->first + i->second > b) b = i->first + i->second;
        i = m.erase(i);
    }
    m[a] = b - a;
}

static void ata_range_remove(std::map<uint64_t,uint64_t> &m,uint64_t a,uint64_t n) {
    if (n == 0) return;
    const uint64_t b = a + n;
    auto i = m.upper_bound(a);
    if (i != m.begin()) --i;
    while (i != m.end() && i->first < b) {
        const uint64_t s = i->first,e = i->first + i->second;
        if (e <= a) { ++i; continue; }
        i = m.erase(i);
        if (s < a) m[s] = a - s;
        if (e > b) { m[b] = e - b; break; }
    }
}

uint64_t IDEATADevice::nvc_pinned_count() const {
    uint64_t n = 0;
    for (const auto &r : nvc_pinned) n += r.second;
    return n;
}

bool IDEATADevice::nvc_covers(uint64_t l,unsigned int n) const {
    if (nvc_pinned.empty() || !f_nvcache()) return false;
    auto i = nvc_pinned.upper_bound(l);
    if (i == nvc_pinned.begin()) return false;
    --i;
    return i->first <= l && i->first + i->second >= l + n;
}

void IDEATADevice::nvc_add(uint64_t l,uint64_t n) {
    ata_range_add(nvc_pinned,l,n);
}

void IDEATADevice::nvc_remove(uint64_t l,uint64_t n) {
    ata_range_remove(nvc_pinned,l,n);
}

/* ADD / REMOVE LBA(S): the LBA range entries have been received */
void IDEATADevice::nvc_data_done() {
    const double now = PIC_FullIndex();
    const double overhead = instant ? 0.00001 : IDE_HD_COMMAND_MS;
    const uint16_t fn = (uint16_t)((feature & 0xFFu) | ((unsigned int)hob_feature << 8u));
    double t = now + overhead;

    for (size_t o=0;o + 8 <= xbuf.size();o += 8) {
        const uint64_t e = host_readq(xbuf.data() + o);
        const uint64_t l = e & 0xFFFFFFFFFFFFull;
        const uint64_t n = e >> 48u;
        if (n == 0) continue;
        if (fn == 0x0010) {
            if (nvc_pinned_count() + n > nvc_size) {
                finish_at(t,0x04/*ABRT: the cache is full*/);
                return;
            }
            nvc_add(l,n);
            /* Populate Immediately: the sectors are read into the cache before completion */
            if (lba[0] & 1u) t = media_access(l,(unsigned int)n,false,t);
        }
        else {
            nvc_remove(l,n);
        }
    }
    const uint64_t left = nvc_size - nvc_pinned_count();
    cmd_ext = true; cmd_lba = true;
    update_address_registers(left);
    finish_at(t);
}

/* ---- power management extensions, transfer modes ---- */

double IDEATADevice::apm_standby_ms() const {
    if (!apm_enabled || apm_level >= 0x80) return 0;
    /* level 01h spins down after 5 seconds of idle time, 7Fh after 20 minutes */
    return 5000.0 + (double)(apm_level - 1u) * (1200000.0 - 5000.0) / 126.0;
}

double IDEATADevice::seek_scale() const {
    if (!aam_enabled || aam_level >= 0xFE) return 1.0;
    const unsigned int lv = aam_level < 0x80 ? 0x80u : aam_level;
    /* minimum acoustic emanation (80h): the heads move about 1.6 times slower */
    return 1.6 - 0.6 * (double)(lv - 0x80u) / (double)(0xFEu - 0x80u);
}

double IDEATADevice::dma_mb_per_s() const {
    static const double udma[7] = { 16.7, 25.0, 33.3, 44.4, 66.7, 100.0, 133.0 };
    static const double mwdma[3] = { 4.2, 13.3, 16.7 };
    if (udma_sel >= 0 && udma_sel < 7) return udma[udma_sel];
    if (mwdma_sel >= 0 && mwdma_sel < 3) return mwdma[mwdma_sel];
    return 16.7; /* the device default after reset: multiword DMA mode 2 timing */
}

bool IDEATADevice::wrv_applies(unsigned int n) {
    if (!wrv_enabled || !f_wrv()) return false;
    uint64_t limit = ~0ull;
    if (wrv_mode == 1) limit = 65536;
    else if (wrv_mode == 2) limit = 8192;
    else if (wrv_mode == 3) limit = wrv_sectors;
    const bool r = wrv_done < limit;
    wrv_done += n;
    return r;
}

/* ---- sector read/write/verify commands of all kinds: PIO single and multiple, DMA, queued, FUA, stream, long ---- */
void IDEATADevice::start_sector_command(unsigned int fl,double now,double overhead) {
    const bool ext = (fl & ATAC_EXT) != 0;

    if (((fl & ATAC_MULT) && multiple_sector_count == 0) || (ext && !f_lba48()) ||
        ((fl & ATAC_DMA) && !has_dma()) || ((fl & ATAC_QUEUED) && !f_tcq()) ||
        ((fl & ATAC_FUA) && !f_fua()) || ((fl & ATAC_STREAM) && !f_stream())) {
        abort_with_error(0x04/*ABRT*/);
        return;
    }
    cmd_count_in_feature = (fl & ATAC_QUEUED) != 0;
    if (!decode_address(ext,false)) {
        cmd_count_in_feature = false;
        abort_with_error(0x10/*IDNF*/);
        return;
    }
    cmd_count_in_feature = false;
    if (fl & ATAC_LONG) cur_count = 1;      /* READ/WRITE LONG: a single sector */
    if (fl & ATAC_QUEUED) queue_tag = (uint8_t)((count >> 3u) & 0x1Fu);
    if (cur_lba >= LBA) {
        sector_error(0x10/*IDNF*/);
        return;
    }
    dma_cmd = (fl & ATAC_DMA) != 0;
    stream_se = false;
    stream_deadline = 0;
    if (fl & ATAC_STREAM) {
        /* Command Completion Time Limit, in units of the streaming performance granularity (1ms) */
        const unsigned int id = feature & 7u;
        unsigned int cctl = hob_feature;
        stream_rc = (feature & 0x40u) != 0;
        if (cctl == 0 && streams[id].valid) cctl = streams[id].cctl;
        if (cctl != 0) stream_deadline = now + (double)cctl;
    }

    progress_count = 0;
    cur_block = block_count();
    if (fl & (ATAC_READ|ATAC_VERIFY)) {
        state = IDE_DEV_BUSY;
        status = IDE_STATUS_BUSY;
        schedule(media_access(cur_lba,cur_block,false,now + overhead));
    }
    else {
        /* the drive does NOT signal an interrupt. it sets DRQ and waits for the first data
         * block to be transferred to it before writing (a DMA command waits for the bus master) */
        state = IDE_DEV_DATA_WRITE;
        status = IDE_STATUS_DRIVE_READY|IDE_STATUS_DRQ;
        if (fl & ATAC_QUEUED) count = (uint16_t)(queue_tag << 3u); /* I/O=0 C/D=0: data from the host */
        prepare_write(0,(fl & ATAC_LONG) ? 512u + 2u * ecc_bytes : 512u * cur_block);
        if (dma_cmd) data_phase_ready();
    }
}

/* a READ/WRITE STREAM command ran out of time: Read/Write Continuous ends it with SE and logs it,
 * otherwise it ends with ABRT */
bool IDEATADevice::stream_timeout() {
    if (stream_deadline == 0 || PIC_FullIndex() <= stream_deadline) return false;

    std::vector<StreamErr> &l = (sector_cmd_flags(command) & ATAC_READ) ? rd_stream_err : wr_stream_err;
    uint16_t &cnt = (sector_cmd_flags(command) & ATAC_READ) ? rd_stream_err_count : wr_stream_err_count;
    StreamErr e;
    e.feature = (uint16_t)((feature & 0xFFu) | ((unsigned int)hob_feature << 8u));
    e.status = 0x61;
    e.error = 0x00;
    e.lba = cur_lba;
    e.count = (uint16_t)cur_count;
    if (l.size() >= 31) l.erase(l.begin());
    l.push_back(e);
    if (cnt < 0xFFFF) cnt++;

    update_address_registers(cur_lba);
    if (stream_rc) {
        count = 0;
        hob_count = 0;
        state = IDE_DEV_READY;
        status = IDE_STATUS_DRIVE_READY|IDE_STATUS_DRIVE_SEEK_COMPLETE|0x20/*SE*/;
        allow_writing = true;
        raise_irq();
    }
    else {
        abort_with_error(0x04/*ABRT*/);
    }
    return true;
}

/* ---- SMART (B0h) ---- */
void IDEATADevice::smart_command(double now,double overhead) {
    const uint8_t fn = (uint8_t)(feature & 0xFFu);
    const uint8_t la = (uint8_t)(lba[0] & 0xFFu);

    if (!f_smart() || (lba[1] & 0xFFu) != 0x4F || (lba[2] & 0xFFu) != 0xC2) {
        abort_with_error(0x04/*ABRT*/);
        return;
    }
    /* while SMART is disabled, only SMART ENABLE OPERATIONS and the SCT command transport work */
    if (!smart_enabled && fn != 0xD8 && !((fn == 0xD5 || fn == 0xD6) && (la == 0xE0 || la == 0xE1))) {
        abort_with_error(0x04/*ABRT*/);
        return;
    }

    /* ATA-3: D0h-D3h, D8h-DAh; ATA/ATAPI-4: D4h; ATA/ATAPI-5: the logs (D5h/D6h) */
    {
        const int L = ata_level();
        if ((fn == 0xD4 && L < 4) || ((fn == 0xD5 || fn == 0xD6) && L < 5)) {
            abort_with_error(0x04/*ABRT*/);
            return;
        }
    }

    switch (fn) {
        case 0xD0: /* SMART READ DATA */
            xbuf.assign(512,0);
            smart_read_data(xbuf.data());
            buf_data_in(now + overhead);
            break;
        case 0xD1: /* SMART READ ATTRIBUTE THRESHOLDS (ATA-3..ATA-5) */
            xbuf.assign(512,0);
            smart_read_thresholds(xbuf.data());
            buf_data_in(now + overhead);
            break;
        case 0xD2: /* SMART ENABLE/DISABLE ATTRIBUTE AUTOSAVE */
            if ((count & 0xFFu) == 0x00) smart_autosave = false;
            else if ((count & 0xFFu) == 0xF1) smart_autosave = true;
            else {
                abort_with_error(0x04/*ABRT*/);
                break;
            }
            finish_at(now + overhead);
            break;
        case 0xD3: /* SMART SAVE ATTRIBUTE VALUES (ATA-3..ATA-5) */
            finish_at(now + overhead + (instant ? 0.0 : rev_ms));
            break;
        case 0xD4: /* SMART EXECUTE OFF-LINE IMMEDIATE */
            {
                const uint8_t sub = la;
                const unsigned int kind = sub & 0x7Fu;
                if (sub == 0x00) {
                    /* off-line data collection: a scan of the disk in the background */
                    smart_offline_status = 0x03;
                    offline_end = now + (instant ? 1.0 : erase_time_ms(false));
                    finish_at(now + overhead);
                    break;
                }
                if (sub == 0x7F) {
                    /* abort the off-line self-test */
                    if (selftest_running) selftest_finish(0x10/*aborted by the host*/);
                    finish_at(now + overhead);
                    break;
                }
                if (kind < 1 || kind > 4 || !f_selftest() ||
                    (kind == 3 && !f_conveyance()) || (kind == 4 && !f_selective())) {
                    abort_with_error(0x04/*ABRT*/);
                    break;
                }
                if (selftest_running) selftest_finish(0x10);
                selftest_start_cmd(sub,(sub & 0x80u) != 0,now);
                if (sub & 0x80u) {
                    /* captive: the command completes when the test is done */
                    const double end = selftest_end;
                    selftest_update(end);
                    if (selftest_status != 0x00) {
                        lba[1] = 0xF4; lba[2] = 0x2C;
                        finish_at(end,0x04/*ABRT: the self-test failed*/);
                    }
                    else {
                        lba[1] = 0x4F; lba[2] = 0xC2;
                        finish_at(end);
                    }
                    break;
                }
                lba[1] = 0x00; lba[2] = 0x00;
                finish_at(now + overhead);
            }
            break;
        case 0xD5: /* SMART READ LOG */
            read_log(false,la,0,count & 0xFFu);
            break;
        case 0xD6: /* SMART WRITE LOG */
            {
                const unsigned int n = count & 0xFFu;
                if (n == 0 || !((la >= 0x80 && la <= 0x9F) || la == 0x09 || la == 0xE0 || la == 0xE1) || log_blocks(la,false) == 0) {
                    abort_with_error(0x04/*ABRT*/);
                    break;
                }
                buf_data_out((size_t)n * 512u);
            }
            break;
        case 0xD8: /* SMART ENABLE OPERATIONS */
            smart_enabled = true;
            finish_at(now + overhead);
            break;
        case 0xD9: /* SMART DISABLE OPERATIONS */
            smart_enabled = false;
            finish_at(now + overhead);
            break;
        case 0xDA: /* SMART RETURN STATUS */
            if (smart_threshold_exceeded()) { lba[1] = 0xF4; lba[2] = 0x2C; }
            else { lba[1] = 0x4F; lba[2] = 0xC2; }
            finish_at(now + overhead);
            break;
        case 0xDB: /* SMART ENABLE/DISABLE AUTOMATIC OFF-LINE (ATA-3) */
            if ((count & 0xFFu) != 0x00 && (count & 0xFFu) != 0xF8) {
                abort_with_error(0x04/*ABRT*/);
                break;
            }
            finish_at(now + overhead);
            break;
        default:
            abort_with_error(0x04/*ABRT*/);
            break;
    }
}

/* ---- SET FEATURES (EFh) ---- */
void IDEATADevice::set_features(double now,double overhead) {
    const uint8_t sc = (uint8_t)(count & 0xFFu);

    if (!ata_setfeature_defined((uint8_t)(feature & 0xFFu),ata_level())) {
        LOG(LOG_MISC,LOG_DEBUG)("SET FEATURES %02xh is not part of ATA-%d",feature,ata_level());
        abort_with_error(0x04/*ABRT*/);
        return;
    }

    switch (feature & 0xFFu) {
        case 0x02: /* enable write cache (the SCT Feature Control state may override it) */
            write_cache = true;
            break;
        case 0x82: /* disable write cache */
            write_cache = false;
            break;
        case 0x03: /* set transfer mode */
            if (sc <= 0x01) {                                   /* PIO default mode */
                pio_mode = -1;
            }
            else if ((sc & 0xF8u) == 0x08) {                    /* PIO flow control mode 0-4 */
                if ((sc & 7u) > 4) { abort_with_error(0x04); return; }
                pio_mode = sc & 7;
            }
            else if ((sc & 0xF8u) == 0x20) {                    /* multiword DMA mode 0-2 */
                if (!has_dma() || !(dco_mdma & ata_level_mdma(ata_level()) & (1u << (sc & 7u)))) { abort_with_error(0x04); return; }
                mwdma_sel = sc & 7;
                udma_sel = -1;
            }
            else if ((sc & 0xF8u) == 0x40) {                    /* Ultra DMA mode 0-6 */
                if (!has_dma() || (sc & 7u) > 6 || !(dco_udma & ata_level_udma(ata_level()) & (1u << (sc & 7u)))) { abort_with_error(0x04); return; }
                udma_sel = sc & 7;
                mwdma_sel = -1;
            }
            else {
                abort_with_error(0x04/*ABRT*/);
                return;
            }
            break;
        case 0x05: /* enable advanced power management */
            if (sc == 0x00 || sc == 0xFF) { abort_with_error(0x04); return; }
            apm_enabled = true;
            apm_level = sc;
            note_activity(now);
            break;
        case 0x85: /* disable advanced power management */
            apm_enabled = false;
            note_activity(now);
            break;
        case 0x06: /* enable Power-Up In Standby */
            if (!f_puis()) { abort_with_error(0x04); return; }
            puis_enabled = true;
            break;
        case 0x86: /* disable Power-Up In Standby */
            if (!f_puis()) { abort_with_error(0x04); return; }
            puis_enabled = false;
            break;
        case 0x07: /* Power-Up In Standby: spin up */
            if (!f_puis()) { abort_with_error(0x04); return; }
            finish_at(spin_up(now + overhead));
            return;
        case 0x0B: /* enable Write-Read-Verify */
            if (!f_wrv() || (lba[0] & 0xFFu) > 3) { abort_with_error(0x04); return; }
            wrv_enabled = true;
            wrv_mode = (uint8_t)(lba[0] & 0xFFu);
            wrv_sectors = (uint64_t)sc * 1024u;
            wrv_done = 0;
            break;
        case 0x8B: /* disable Write-Read-Verify */
            if (!f_wrv()) { abort_with_error(0x04); return; }
            wrv_enabled = false;
            break;
        case 0x42: /* enable Automatic Acoustic Management */
            if (!f_aam() || sc == 0xFF) { abort_with_error(0x04); return; }
            aam_enabled = true;
            aam_level = (sc == 0x00) ? 0x80 : sc;
            break;
        case 0xC2: /* disable Automatic Acoustic Management */
            if (!f_aam()) { abort_with_error(0x04); return; }
            aam_enabled = false;
            break;
        case 0x43: /* typical host interface sector times (streaming) */
            if (!f_stream()) { abort_with_error(0x04); return; }
            break;
        case 0x5D: case 0xDD: /* enable/disable release interrupt (TCQ) */
            if (!f_tcq()) { abort_with_error(0x04); return; }
            rel_irq_en = (feature & 0xFFu) == 0x5D;
            break;
        case 0x5E: case 0xDE: /* enable/disable SERVICE interrupt (TCQ) */
            if (!f_tcq()) { abort_with_error(0x04); return; }
            serv_irq_en = (feature & 0xFFu) == 0x5E;
            break;
        case 0xAA: /* enable read look-ahead */
            read_lookahead = true;
            break;
        case 0x55: /* disable read look-ahead */
            read_lookahead = false;
            ra_valid = false;
            break;
        case 0x66: /* disable reverting to power-on defaults */
            revert_defaults = false;
            break;
        case 0xCC: /* enable reverting to power-on defaults */
            revert_defaults = true;
            break;
        case 0x04: case 0x84: /* ATA-3: enable/disable all automatic defect reassignment */
            break;
        case 0x44: /* ATA-1..3: number of vendor specific bytes on READ/WRITE LONG */
            if (sc < 4 || sc > 64) { abort_with_error(0x04); return; }
            ecc_bytes = sc;
            break;
        case 0xBB: /* ATA-1..3: 4 bytes of vendor specific data on READ/WRITE LONG */
            ecc_bytes = 4;
            break;
        case 0x33: case 0x99: /* ATA-1..3: disable/enable retries */
        case 0x54: /* ATA-1..3: set cache segments */
        case 0x77: case 0x88: /* ATA-1..3: disable/enable ECC */
        case 0x9A: /* ATA-1..3: set maximum average current */
        case 0xAB: /* ATA-1..3: set maximum prefetch */
            break;
        default:
            /* 01h/81h 8-bit PIO and 0Ah/8Ah CFA power mode (CFA devices only), 31h/95h media status
             * notification (removable media only), Serial ATA features, reserved values */
            LOG(LOG_MISC,LOG_DEBUG)("SET FEATURES %02xh SC=%02x SN=%02x CL=%02x CH=%02x",feature,count,lba[0],lba[1],lba[2]);
            abort_with_error(0x04/*ABRT*/);
            return;
    }
    finish_at(now + overhead);
}

/* ---- commands of the feature sets that are not sector reads or writes ---- */
bool IDEATADevice::feature_command(uint8_t cmd,double now,double overhead) {
    switch (cmd) {
        case 0x2F: /* READ LOG EXT */
        case 0x47: /* READ LOG DMA EXT */
            if (cmd == 0x47 && !has_dma()) { abort_with_error(0x04); return true; }
            dma_cmd = (cmd == 0x47);
            read_log(true,(uint8_t)(lba[0] & 0xFFu),(unsigned int)(lba[2] & 0xFFu) | ((unsigned int)hob_lba[0] << 8u),
                (unsigned int)(count & 0xFFu) | ((unsigned int)hob_count << 8u));
            return true;
        case 0x3F: /* WRITE LOG EXT */
        case 0x57: /* WRITE LOG DMA EXT */
            {
                const uint8_t la = (uint8_t)(lba[0] & 0xFFu);
                const unsigned int n = (unsigned int)(count & 0xFFu) | ((unsigned int)hob_count << 8u);
                if ((cmd == 0x57 && !has_dma()) || n == 0 || !((la >= 0x80 && la <= 0x9F) || la == 0xE0 || la == 0xE1)) {
                    abort_with_error(0x04/*ABRT*/);
                    return true;
                }
                dma_cmd = (cmd == 0x57);
                buf_data_out((size_t)n * 512u);
            }
            return true;
        case 0x37: /* SET MAX ADDRESS EXT */
            if (!f_hpa() || !f_lba48() || prev_cmd != 0x27 || !prev_ok) { abort_with_error(0x04); return true; }
            set_max_address(true);
            return true;
        case 0xF9: /* SET MAX ADDRESS, or SET MAX security extensions */
            if (!f_hpa()) { abort_with_error(0x04); return true; }
            if (prev_cmd == 0xF8 && prev_ok) set_max_address(false);
            else set_max(false);
            return true;
        case 0x45: /* WRITE UNCORRECTABLE EXT */
            {
                const uint8_t opt = (uint8_t)(feature & 0xFFu);
                if (!f_wunc() || !(opt == 0x55 || opt == 0x5A || opt == 0xA5 || opt == 0xAA)) {
                    abort_with_error(0x04/*ABRT*/);
                    return true;
                }
                if (!decode_address(true,false)) { abort_with_error(0x04); return true; }
                if (cur_lba + cur_count > LBA) { sector_error(0x10/*IDNF*/); return true; }
                const uint8_t logit = (opt == 0x55 || opt == 0xA5) ? 1 : 0;
                for (uint64_t i=0;i < cur_count;i++) unc_sectors[cur_lba + i] = logit;
                finish_at(now + overhead);
            }
            return true;
        case 0x50: /* FORMAT TRACK (ATA-1..3) */
            if (drivehead & 0x40) {
                cur_lba = (uint64_t)(lba[0] & 0xFFu) | ((uint64_t)(lba[1] & 0xFFu) << 8u) | ((uint64_t)(lba[2] & 0xFFu) << 16u) |
                    ((uint64_t)(drivehead & 0xFu) << 24u);
            }
            else {
                const unsigned int c = ide_chs_cylinder(lba),h = drivehead & 0xFu;
                if (h >= heads || c >= cyls) { abort_with_error(0x10); return true; }
                cur_lba = ((uint64_t)c * heads + h) * sects;
            }
            if (cur_lba >= LBA) { abort_with_error(0x10/*IDNF*/); return true; }
            buf_data_out(512);
            return true;
        case 0xE9: /* WRITE SAME (ATA-1): 22h the sectors in the registers, DDh the whole disk */
            if ((feature & 0xFFu) == 0x22) {
                if (!decode_address(false,true)) { abort_with_error(0x10); return true; }
            }
            else if ((feature & 0xFFu) == 0xDD) {
                cmd_ext = false; cmd_lba = (drivehead & 0x40) != 0;
                cur_lba = 0;
                cur_count = (uint32_t)(LBA > 0xFFFFFFFFull ? 0xFFFFFFFFull : LBA);
            }
            else {
                abort_with_error(0x04/*ABRT*/);
                return true;
            }
            buf_data_out(512);
            return true;
        case 0x51: /* CONFIGURE STREAM */
            {
                const unsigned int id = (hob_feature >> 0u) & 7u; /* Feature (10:8) */
                if (!f_stream()) { abort_with_error(0x04); return true; }
                if (hob_feature & 0x80u) {
                    streams[id].valid = true;
                    streams[id].cctl = (uint8_t)(feature & 0xFFu);
                    streams[id].au = (uint16_t)((count & 0xFFu) | ((unsigned int)hob_count << 8u));
                }
                else {
                    if (!streams[id].valid) { abort_with_error(0x04); return true; }
                    streams[id].valid = false;
                }
                finish_at(now + overhead);
            }
            return true;
        case 0x5C: /* TRUSTED RECEIVE */
        case 0x5D: /* TRUSTED RECEIVE DMA */
            {
                const unsigned int proto = feature & 0xFFu;
                const unsigned int blocks = (unsigned int)(count & 0xFFu) | ((unsigned int)(lba[0] & 0xFFu) << 8u);
                const unsigned int sp = (unsigned int)(lba[1] & 0xFFu) | ((unsigned int)(lba[2] & 0xFFu) << 8u);
                if (!f_trusted() || (cmd == 0x5D && !has_dma()) || proto != 0x00 || sp > 0x0001) {
                    abort_with_error(0x04/*ABRT*/);
                    return true;
                }
                dma_cmd = (cmd == 0x5D);
                xbuf.assign((size_t)blocks * 512u,0);
                if (blocks != 0 && sp == 0x0000) {
                    /* supported security protocols: 00h only */
                    xbuf[7] = 1;
                    xbuf[8] = 0x00;
                }
                /* SP_Specific 0001h: no certificate (length 0) */
                buf_data_in(now + overhead);
            }
            return true;
        case 0x5E: /* TRUSTED SEND */
        case 0x5F: /* TRUSTED SEND DMA: no security protocol takes data */
            abort_with_error(0x04/*ABRT*/);
            return true;
        case 0x92: /* DOWNLOAD MICROCODE */
            {
                const uint8_t mode = (uint8_t)(feature & 0xFFu);
                const unsigned int blocks = (unsigned int)(count & 0xFFu) | ((unsigned int)(lba[0] & 0xFFu) << 8u);
                if ((mode != 0x01 && mode != 0x03 && mode != 0x07) || (mode == 0x03 && ata_level() < 8)) { abort_with_error(0x04); return true; }
                if (blocks == 0) { finish_at(now + overhead); return true; }
                buf_data_out((size_t)blocks * 512u);
            }
            return true;
        case 0xA2: /* SERVICE: the device never releases the bus, nothing to service */
            abort_with_error(0x04/*ABRT*/);
            return true;
        case 0xB0: /* SMART */
            smart_command(now,overhead);
            return true;
        case 0xB1: /* DEVICE CONFIGURATION OVERLAY */
            if (dco_frozen) { abort_with_error(0x04); return true; }
            switch (feature & 0xFFu) {
                case 0xC0: /* DEVICE CONFIGURATION RESTORE */
                    if (!dco_reduced || LBA < native_LBA) { abort_with_error(0x04); return true; }
                    dco_mdma = 0x0007; dco_udma = 0x003F; dco_w7 = 0x7BFF; dco_w21 = 0xF000;
                    dco_maxlba = 0; dco_reduced = false;
                    native_LBA = factory_LBA;
                    LBA = native_LBA;
                    hpa_nv_max = 0;
                    sct_segment_init = false;
                    finish_at(now + overhead);
                    return true;
                case 0xC1: /* DEVICE CONFIGURATION FREEZE LOCK */
                    dco_frozen = true;
                    finish_at(now + overhead);
                    return true;
                case 0xC2: /* DEVICE CONFIGURATION IDENTIFY */
                    {
                        xbuf.assign(512,0);
                        uint8_t *d = xbuf.data();
                        host_writew(d+0,0x0002);
                        host_writew(d+2,0x0007);
                        host_writew(d+4,0x003F);
                        host_writew(d+6,(uint16_t)(factory_LBA - 1u));
                        host_writew(d+8,(uint16_t)((factory_LBA - 1u) >> 16u));
                        host_writew(d+10,(uint16_t)((factory_LBA - 1u) >> 32u));
                        host_writew(d+14,0x7BFF);
                        host_writew(d+42,0xF000);
                        d[510] = 0xA5;
                        uint8_t sum = 0;
                        for (unsigned int i=0;i < 511;i++) sum += d[i];
                        d[511] = (uint8_t)(0u - sum);
                        buf_data_in(now + overhead);
                    }
                    return true;
                case 0xC3: /* DEVICE CONFIGURATION SET */
                    buf_data_out(512);
                    return true;
                default:
                    abort_with_error(0x04/*ABRT*/);
                    return true;
            }
        case 0xB6: /* NV Cache */
            {
                const uint16_t fn = (uint16_t)((feature & 0xFFu) | ((unsigned int)hob_feature << 8u));
                const unsigned int n = (unsigned int)(count & 0xFFu) | ((unsigned int)hob_count << 8u);
                if (fn <= 0x0001) {
                    if (!f_nvpm()) { abort_with_error(0x04); return true; }
                    if (fn == 0x0000) { nvc_pm = true; nvc_min_high_s = (uint16_t)n; }
                    else nvc_pm = false;
                    note_activity(now);
                    finish_at(now + overhead);
                    return true;
                }
                if (!f_nvcache() || (fn >= 0x0010 && fn <= 0x0013 && !has_dma())) { abort_with_error(0x04); return true; }
                switch (fn) {
                    case 0x0010: /* ADD LBA(S) TO NV CACHE PINNED SET */
                    case 0x0011: /* REMOVE LBA(S) FROM NV CACHE PINNED SET */
                        if (fn == 0x0011 && (lba[0] & 1u)) {
                            /* Unpin All */
                            nvc_pinned.clear();
                            cmd_ext = true; cmd_lba = true;
                            update_address_registers(nvc_size);
                            finish_at(now + overhead);
                            return true;
                        }
                        dma_cmd = true;
                        buf_data_out((size_t)(n ? n : 65536u) * 512u);
                        return true;
                    case 0x0012: /* QUERY NV CACHE PINNED SET */
                        {
                            const uint64_t from = (uint64_t)(lba[0] & 0xFFu) | ((uint64_t)(lba[1] & 0xFFu) << 8u) |
                                ((uint64_t)(lba[2] & 0xFFu) << 16u) | ((uint64_t)hob_lba[0] << 24u) |
                                ((uint64_t)hob_lba[1] << 32u) | ((uint64_t)hob_lba[2] << 40u);
                            xbuf.assign((size_t)(n ? n : 65536u) * 512u,0);
                            size_t o = 0;
                            for (const auto &r : nvc_pinned) {
                                uint64_t a = r.first,len = r.second;
                                if (a + len <= from) continue;
                                if (a < from) { len -= from - a; a = from; }
                                while (len != 0 && o + 8 <= xbuf.size()) {
                                    const uint64_t piece = len > 0xFFFFu ? 0xFFFFu : len;
                                    host_writeq(xbuf.data() + o,a | (piece << 48u));
                                    o += 8; a += piece; len -= piece;
                                }
                            }
                            dma_cmd = true;
                            cmd_ext = true; cmd_lba = true;
                            update_address_registers(nvc_size - nvc_pinned_count());
                            buf_data_in(now + overhead);
                        }
                        return true;
                    case 0x0013: /* QUERY NV CACHE MISSES */
                        xbuf.assign(512,0);
                        for (size_t i=0;i < nvc_misses.size() && i < 64;i++)
                            host_writeq(xbuf.data() + i*8u,nvc_misses[i].first | ((uint64_t)nvc_misses[i].second << 48u));
                        dma_cmd = true;
                        buf_data_in(now + overhead);
                        return true;
                    case 0x0014: /* FLUSH NV CACHE: there is no unpinned data to flush */
                        cmd_ext = true; cmd_lba = true;
                        update_address_registers(0);
                        finish_at(now + overhead);
                        return true;
                    default:
                        abort_with_error(0x04/*ABRT*/);
                        return true;
                }
            }
        case 0xE4: /* READ BUFFER */
            xbuf.assign(rw_buffer,rw_buffer + 512);
            buf_data_in(now + overhead);
            return true;
        case 0xE8: /* WRITE BUFFER */
            buf_data_out(512);
            return true;
        case 0xEE: /* IDENTIFY DEVICE DMA (ATA-3) */
            if (!has_dma()) { abort_with_error(0x04); return true; }
            generate_identify_device();
            xbuf.assign(sector,sector + 512);
            dma_cmd = true;
            buf_data_in(now + ((faked_command || instant) ? 0.000001 : ide_identify_command_delay));
            return true;
        case 0xF1: /* SECURITY SET PASSWORD */
        case 0xF2: /* SECURITY UNLOCK */
        case 0xF4: /* SECURITY ERASE UNIT */
        case 0xF6: /* SECURITY DISABLE PASSWORD */
            if (!f_security() || sec_frozen || (sec_locked && (cmd == 0xF1 || cmd == 0xF6)) ||
                (sec_attempts == 0 && (cmd == 0xF2 || cmd == 0xF4)) ||
                (cmd == 0xF4 && (prev_cmd != 0xF3 || !prev_ok))) {
                abort_with_error(0x04/*ABRT*/);
                return true;
            }
            buf_data_out(512);
            return true;
        case 0xF3: /* SECURITY ERASE PREPARE */
            if (!f_security() || sec_frozen) { abort_with_error(0x04); return true; }
            finish_at(now + overhead);
            return true;
        case 0xF5: /* SECURITY FREEZE LOCK */
            if (!f_security() || sec_locked) { abort_with_error(0x04); return true; }
            sec_frozen = true;
            finish_at(now + overhead);
            return true;
        case 0x03: /* CFA REQUEST EXTENDED ERROR CODE */
        case 0x38: /* CFA WRITE SECTORS WITHOUT ERASE */
        case 0x87: /* CFA TRANSLATE SECTOR */
        case 0xC0: /* CFA ERASE SECTORS */
        case 0xCD: /* CFA WRITE MULTIPLE WITHOUT ERASE */
        case 0xD1: /* CHECK MEDIA CARD TYPE */
            /* this is not a CompactFlash device and has no media card pass through */
        case 0xDA: /* GET MEDIA STATUS */
        case 0xDB: /* ACKNOWLEDGE MEDIA CHANGE (ATA-1, ATA-2) */
        case 0xDC: /* BOOT - POST-BOOT (ATA-1, ATA-2) */
        case 0xDD: /* BOOT - PRE-BOOT (ATA-1, ATA-2) */
        case 0xDE: /* DOOR LOCK / MEDIA LOCK */
        case 0xDF: /* DOOR UNLOCK / MEDIA UNLOCK */
        case 0xED: /* MEDIA EJECT */
            /* a fixed disk does not implement the Removable Media (Status Notification) feature sets */
            abort_with_error(0x04/*ABRT*/);
            return true;
        default:
            break;
    }
    return false;
}

void IDEATADevice::writecommand(uint8_t cmd) {
    if (!command_interruption_ok(cmd))
        return;

    /* a device in sleep mode only responds to a reset */
    if (power == PWR_SLEEP) {
        LOG(LOG_MISC,LOG_DEBUG)("IDE ATA: command %02x while asleep, aborted (needs a reset)",cmd);
        command = cmd;
        abort_with_error(0x04/*ABRT*/);
        return;
    }

    /* if the drive is asleep, then writing a command wakes it up */
    interface_wakeup();

    const double now = PIC_FullIndex();
    const double overhead = (instant || faked_command) ? 0.00001 : IDE_HD_COMMAND_MS;

    /* drive is ready to accept command */
    allow_writing = false;
    command = cmd;

    /* the command before this one: SET MAX ADDRESS has to follow READ NATIVE MAX ADDRESS,
     * SECURITY ERASE UNIT has to follow SECURITY ERASE PREPARE */
    prev_cmd = last_cmd;
    prev_feature = last_feature;
    prev_ok = !(status & IDE_STATUS_ERROR);
    last_cmd = cmd;
    last_feature = (uint16_t)((feature & 0xFFu) | ((unsigned int)hob_feature << 8u));
    xk = XK_NONE;
    dma_cmd = false;
    if (!faked_command) record_command();
    selftest_update(now);
    /* a background SCT Write Same ends when another command comes in, except a read of the SCT status */
    if (sct_ws_background && fill_kind == FILL_SCT) {
        const bool status_read = (cmd == 0x2F || cmd == 0x47 || (cmd == 0xB0 && (feature & 0xFFu) == 0xD5)) && (lba[0] & 0xFFu) == 0xE0;
        if (!status_read) sct_write_same_stop(now);
    }
    /* the command has to exist in the ATA standard the device follows */
    if (!faked_command && !ata_opcode_defined(cmd,ata_level())) {
        LOG(LOG_MISC,LOG_DEBUG)("IDE ATA: command %02x is not part of ATA-%d, aborted",cmd,ata_level());
        abort_with_error(0x04/*ABRT*/);
        return;
    }
    /* Security: a locked device only takes a few commands */
    if (sec_locked && security_blocks(cmd)) {
        abort_with_error(0x04/*ABRT*/);
        return;
    }

    /* reads, writes and verifies of all kinds */
    {
        const unsigned int fl = sector_cmd_flags(cmd);
        if (fl != 0) {
            start_sector_command(fl,now,overhead);
            return;
        }
    }

    switch (cmd) {
        case 0x00: /* NOP: always aborted (subcommand 00h would also abort a TCQ queue, which never exists) */
            abort_with_error(0x04/*ABRT*/);
            break;
        case 0x08: /* DEVICE RESET */
            /* NTS: This is a PACKET device command. Hard disks are supposed to abort it, but
             *      testing suggests ATA hard drives fire an IRQ and report ready. In fact, Windows 95
             *      won't detect hard drives that don't fire an IRQ in response */
            status = IDE_STATUS_DRIVE_READY|IDE_STATUS_DRIVE_SEEK_COMPLETE;
            drivehead &= 0x10;
            count = 0x01; lba[0] = 0x01; feature = 0x00;
            lba[1] = lba[2] = 0;
            raise_irq();
            allow_writing = true;
            break;
        case 0x10: case 0x11: case 0x12: case 0x13: case 0x14: case 0x15: case 0x16: case 0x17: /* RECALIBRATE (1xh) */
        case 0x18: case 0x19: case 0x1A: case 0x1B: case 0x1C: case 0x1D: case 0x1E: case 0x1F:
            /* "if the command is executed in CHS mode, then ... sector number register shall be 1.
             *  if executed in LAB mode, then ... sector number register shall be 0" */
            if (drivehead & 0x40) lba[0] = 0x00;
            else lba[0] = 0x01;
            drivehead &= 0x10;
            lba[1] = lba[2] = 0;
            feature = 0x00;
            state = IDE_DEV_BUSY;
            status = IDE_STATUS_BUSY;
            {
                double t = spin_up(now + overhead);
                if (!instant && !faked_command) t += seek_ms(0);
                head_cyl = 0;
                ra_valid = false;
                schedule(t);
            }
            break;
        case 0x70: case 0x71: case 0x72: case 0x73: case 0x74: case 0x75: case 0x76: case 0x77: /* SEEK (7xh) */
        case 0x78: case 0x79: case 0x7A: case 0x7B: case 0x7C: case 0x7D: case 0x7E: case 0x7F:
            if (!decode_address(false,true)) {
                abort_with_error(0x10/*IDNF*/);
                break;
            }
            state = IDE_DEV_BUSY;
            status = IDE_STATUS_BUSY;
            {
                double t = spin_up(now + overhead);
                const uint64_t cyl = (cur_lba / media_spt) / media_heads;
                if (!instant && !faked_command) t += seek_ms(cyl);
                head_cyl = cyl;
                note_activity(t);
                schedule(t);
            }
            break;
        case 0x91: /* INITIALIZE DEVICE PARAMETERS */
            if ((unsigned int)count != (unsigned int)sects || (unsigned int)((drivehead&0xF)+1) != (unsigned int)heads) {
                if (count == 0) {
                    LOG_MSG("IDE warning: OS attempted to change geometry to invalid H/S %u/%u\n",
                        count,(drivehead&0xF)+1);
                    abort_with_error(0x04/*ABRT*/);
                    return;
                }
                else {
                    unsigned int ncyls;

                    ncyls = (phys_cyls * phys_heads * phys_sects);
                    ncyls += (count * ((unsigned int)(drivehead&0xF)+1u)) - 1u;
                    ncyls /= count * ((unsigned int)(drivehead&0xF)+1u);

                    /* the OS is changing logical disk geometry, so update our head/sector count (needed for Windows ME) */
                    LOG_MSG("IDE warning: OS is changing logical geometry from C/H/S %u/%u/%u to logical H/S %u/%u/%u\n",
                        (int)cyls,(int)heads,(int)sects,
                        (int)ncyls,(int)((drivehead&0xF)+1),(int)count);
                    LOG_MSG("             Compatibility issues may occur if the OS tries to use INT 13 at the same time!\n");

                    cyls = ncyls;
                    sects = count;
                    heads = (drivehead&0xFu)+1u;
                }
            }

            status = IDE_STATUS_DRIVE_READY|IDE_STATUS_DRIVE_SEEK_COMPLETE;
            allow_writing = true;
            raise_irq(); // NTS: The Linux kernel will pause for up to 30 seconds waiting for this command to issue an IRQ if we don't do this
            break;
        case 0xC6: /* SET MULTIPLE MODE */
            /* only sector counts 1, 2, 4, 8, 16, 32, 64, and 128 are legal by standard.
             * NTS: There's a bug in VirtualBox that makes 0 legal too! */
            if (count != 0 && count <= multiple_sector_max && is_power_of_2(count)) {
                multiple_sector_count = count;
                status = IDE_STATUS_DRIVE_READY|IDE_STATUS_DRIVE_SEEK_COMPLETE;
                state = IDE_DEV_READY;
                allow_writing = true;
                raise_irq();
            }
            else {
                abort_with_error(0x04/*ABRT*/);
            }
            break;
        case 0xA0:/*ATAPI PACKET*/
            /* We're not an ATAPI packet device!
             * Windows 95 seems to issue this at startup to hard drives. Duh. */
            /* fall through */
        case 0xA1: /* IDENTIFY PACKET DEVICE */
            /* We are not an ATAPI packet device.
             * Most MS-DOS drivers and Windows 95 like to issue both IDENTIFY ATA and IDENTIFY ATAPI commands.
             * I also gather from some contributors on the github comments that people think our "Unknown IDE/ATA command"
             * error message is part of some other error in the emulation. Rather than put up with that, we'll just
             * silently abort the command with an error. The registers keep the ATA signature. */
            abort_normal();
            status = IDE_STATUS_ERROR|IDE_STATUS_DRIVE_READY|IDE_STATUS_DRIVE_SEEK_COMPLETE;
            drivehead &= 0x30;
            count = 0x01;
            lba[0] = 0x01;
            feature = 0x04; /* abort */
            lba[1] = 0x00;
            lba[2] = 0x00;
            raise_irq();
            allow_writing = true;
            break;
        case 0xE7: /* FLUSH CACHE */
        case 0xEA: /* FLUSH CACHE EXT */
            /* NTS: Windows 2000 and Windows XP like this command a lot. They REALLY REALLY like
             *      to issue this command a lot, especially during the install phase. */
            /* done when the write cache has been written to the disk */
            state = IDE_DEV_BUSY;
            status = IDE_STATUS_BUSY;
            schedule(mech_free_at > now + overhead ? mech_free_at : now + overhead);
            break;
        case 0xE0: case 0x94: /* STANDBY IMMEDIATE */
        case 0xE2: case 0x96: /* STANDBY (sector count = standby timer) */
        case 0xE6: case 0x99: /* SLEEP */
            if (cmd == 0xE2 || cmd == 0x96) set_standby_timer((uint8_t)count);
            if ((cmd == 0xE6 || cmd == 0x99) && selftest_running) selftest_finish(0x10/*aborted*/);
            state = IDE_DEV_BUSY;
            status = IDE_STATUS_BUSY;
            {
                /* the write cache is written first, then the disk spins down */
                double t = mech_free_at > now + overhead ? mech_free_at : now + overhead;
                if (spinning && !instant && !faked_command) t += spindown_ms;
                spin_down(t,cmd == 0xE6 || cmd == 0x99);
                schedule(t);
            }
            break;
        case 0xE1: case 0x95: /* IDLE IMMEDIATE */
        case 0xE3: case 0x97: /* IDLE (sector count = standby timer) */
            if (cmd == 0xE1 && ata_level() >= 7 && (feature & 0xFFu) == 0x44 && (lba[0] & 0xFFu) == 0x4C && (lba[1] & 0xFFu) == 0x4E &&
                (lba[2] & 0xFFu) == 0x55) {
                /* UNLOAD FEATURE: read look-ahead and write-behind stop, the heads go onto the ramp */
                ra_valid = false;
                heads_unloaded = true;
                unload_count++;
                power = PWR_IDLE;
                lba[0] = 0xC4;
                finish_at((instant || faked_command) ? now + overhead : now + 500.0);
                break;
            }
            if (cmd == 0xE3 || cmd == 0x97) set_standby_timer((uint8_t)count);
            state = IDE_DEV_BUSY;
            status = IDE_STATUS_BUSY;
            {
                /* idle: the disk spins, the interface is ready */
                const double t = spin_up(now + overhead);
                power = PWR_IDLE;
                note_activity(t);
                schedule(t);
            }
            break;
        case 0xE5: case 0x98: /* CHECK POWER MODE */
            /* sector count: 00h standby (or spinning down/up), 80h idle, FFh active or idle */
            if (nvc_pm && f_nvpm()) count = (!spinning || now < spin_ready_at) ? 0x40 : 0x41;
            else if (!spinning || now < spin_ready_at) count = 0x00;
            else if (power == PWR_IDLE) count = 0x80;
            else count = 0xFF;
            status = IDE_STATUS_DRIVE_READY|IDE_STATUS_DRIVE_SEEK_COMPLETE;
            state = IDE_DEV_READY;
            allow_writing = true;
            raise_irq();
            break;
        case 0xEC: /* IDENTIFY DEVICE */
            state = IDE_DEV_BUSY;
            status = IDE_STATUS_BUSY;
            schedule(now + ((faked_command || instant) ? 0.000001 : ide_identify_command_delay));
            break;
        case 0xEF: /* SET FEATURES */
            set_features(now,overhead);
            break;
        case 0xF8: /* READ NATIVE MAX ADDRESS */
            if (!(drivehead & 0x40)) {
                abort_with_error(0x04/*ABRT*/);
                break;
            }
            cmd_ext = false;
            cmd_lba = true;
            update_address_registers(native_LBA > 0x10000000ull ? 0x0FFFFFFFull : native_LBA - 1u);
            status = IDE_STATUS_DRIVE_READY|IDE_STATUS_DRIVE_SEEK_COMPLETE;
            state = IDE_DEV_READY;
            allow_writing = true;
            raise_irq();
            break;
        case 0x27: /* READ NATIVE MAX ADDRESS EXT */
            if (!f_lba48() || !(drivehead & 0x40)) {
                abort_with_error(0x04/*ABRT*/);
                break;
            }
            cmd_ext = true;
            cmd_lba = true;
            update_address_registers(native_LBA - 1u);
            status = IDE_STATUS_DRIVE_READY|IDE_STATUS_DRIVE_SEEK_COMPLETE;
            state = IDE_DEV_READY;
            allow_writing = true;
            raise_irq();
            break;
        default:
            if (feature_command(cmd,now,overhead)) break;
            LOG(LOG_MISC,LOG_DEBUG)("Unknown IDE/ATA command %02X",cmd);
            abort_with_error(0x04/*ABRT*/);
            break;
    }
}

void IDEDevice::deselect() {
}

/* the hard disk or CD-ROM class override of this member is responsible for checking
   the head value and clamping within range if C/H/S mode is selected */
void IDEDevice::select(uint8_t ndh,bool switched_to) {
    (void)switched_to;//UNUSED
    (void)ndh;//UNUSED
    /* NTS: I thought there was some delay between selecting a drive and sending a command.
        Apparently I was wrong. */
    if (allow_writing) drivehead = ndh;
//  status = (!asleep)?(IDE_STATUS_DRIVE_READY|IDE_STATUS_DRIVE_SEEK_COMPLETE):0;
//  allow_writing = !asleep;
//  state = IDE_DEV_READY;
}

IDEController::IDEController(Section* configuration,unsigned char index) : IDEController(configuration,index,NULL,NULL) {
}

IDEController::IDEController(Section* configuration,unsigned char index,SCSIHost *scsi_host,SATAHost *sata_host) : Module_base(configuration),scsi(scsi_host),sata(sata_host) {
    Section_prop * section=static_cast<Section_prop *>(configuration);
    const bool ide = scsi_host == NULL && sata_host == NULL;
    int i;

    /* the [scsi] and [sata] sections only have the settings of the drives */
    register_pnp = ide && section->Get_bool("pnp");
    int13fakeio = ide && section->Get_bool("int13fakeio");
    int13fakev86io = ide && section->Get_bool("int13fakev86io");
    enable_pio32 = ide && section->Get_bool("enable pio32");
    ignore_pio32 = ide && section->Get_bool("ignore pio32");
    spinup_time = section->Get_int("cd-rom spinup time");
    spindown_timeout = section->Get_int("cd-rom spindown timeout");
    cd_insertion_time = section->Get_int("cd-rom insertion delay");
    cd_instant = section->Get_bool("cd-rom instant mode");
    cd_max_speed = section->Get_int("cd-rom max speed");
    cd_tray_time = section->Get_int("cd-rom tray time");
    if (ide) {
        const std::string st = section->Get_string("ata standard");
        if (st.size() == 4 && st.compare(0,3,"ata") == 0 && st[3] >= '1' && st[3] <= '8') ata_standard = st[3] - '0';
        else ata_standard = 0; /* auto */
    }
    hd_instant = section->Get_bool("hard disk instant mode");
    hd_rpm = section->Get_int("hard disk rpm");
    hd_spinup_time = ide ? section->Get_int("hard disk spinup time") : 0;

    host_reset = false;
    hob = false;
    irq_pending = false;
    interrupt_enable = true;
    interface_index = index;
    device[0] = NULL;
    device[1] = NULL;
    base_io = 0;
    select = 0;
    alt_io = 0;
    IRQ = -1;

    if (!ide) return; /* SCSI bus, SATA port: no registers, no interrupt */

    i = section->Get_int("irq");
    if (i > 0 && i <= 15) IRQ = i;

    i = section->Get_hex("io");
    if (i >= 0x100 && i <= 0x3FF) base_io = (unsigned int)(i & ~7);

    i = section->Get_hex("altio");
    if (i >= 0x100 && i <= 0x3FF) alt_io = (unsigned int)(i & ~1);

    if (IS_PC98_ARCH) {
        /* PC-98 evidently maps all IDE controllers to one set of I/O ports and allows
         * "bank switching" between them through I/O ports 430h-435h. This is also why
         * the IDE emulation will NOT register I/O ports per controller in PC-98 mode.
         * If PC-98 supports IDE controllers outside this scheme, then that shall be
         * implemented later. */
        IRQ = 9; // INT 8+9 = 17 = 11h
        alt_io = 0x74C; // even
        base_io = 0x640; // even
    }
    else if (index < sizeof(IDE_default_IRQs)) {
        if (IRQ < 0) IRQ = IDE_default_IRQs[index];
        if (alt_io == 0) alt_io = IDE_default_alts[index];
        if (base_io == 0) base_io = IDE_default_bases[index];
    }
    else {
        if (IRQ < 0 || alt_io == 0 || base_io == 0)
            LOG_MSG("WARNING: IDE interface %u: Insufficient resources assigned by dosbox-x.conf, and no appropriate default resources for this interface.",index);
    }
}

void IDEController::register_isapnp() {
    if (IS_PC98_ARCH)
        return;

    /* With a PCI bus master IDE function the channel belongs to that PCI device (in compatibility mode
     * at its legacy ports), as on real hardware. Reporting it to the OS as an ISA PnP IDE controller
     * as well makes Windows load two drivers for the same channel (blue screen). */
    if (bm != NULL) {
        if (register_pnp) LOG_MSG("IDE: %s controller is part of the PCI bus master IDE function, not listed as ISA PnP",ideslot[interface_index]);
        return;
    }

    if (register_pnp && base_io > 0 && alt_io > 0) {
        unsigned char tmp[256];
        unsigned int i;

        const unsigned char h1[9] = {
            ISAPNP_SYSDEV_HEADER(
                ISAPNP_ID('P','N','P',0x0,0x6,0x0,0x0), /* PNP0600 Generic ESDI/IDE/ATA compatible hard disk controller */
                ISAPNP_TYPE(0x01,0x01,0x00),        /* type: Mass Storage Device / IDE / Generic */
                0x0001 | 0x0002)
        };

        i = 0;
        memcpy(tmp+i,h1,9); i += 9;         /* can't disable, can't configure */
        /*----------allocated--------*/
        tmp[i+0] = (8 << 3) | 7;            /* IO resource */
        tmp[i+1] = 0x01;                /* 16-bit decode */
        host_writew(tmp+i+2,base_io);           /* min */
        host_writew(tmp+i+4,base_io);           /* max */
        tmp[i+6] = 0x08;                /* align */
        tmp[i+7] = 0x08;                /* length */
        i += 7+1;

        tmp[i+0] = (8 << 3) | 7;            /* IO resource */
        tmp[i+1] = 0x01;                /* 16-bit decode */
        host_writew(tmp+i+2,alt_io);            /* min */
        host_writew(tmp+i+4,alt_io);            /* max */
        tmp[i+6] = 0x01;                /* align */
        if (alt_io == 0x3F6 && fdc_takes_port_3F7())
            tmp[i+7] = 0x01;            /* length 1 (so as not to conflict with floppy controller at 0x3F7) */
        else
            tmp[i+7] = 0x02;            /* length 2 */
        i += 7+1;

        if (IRQ > 0) {
            /* NTS: Even though the ISA Plug & Play standard documents a 2 byte version (only the IRQ mask)
	     *      and a 3 byte version (IRQ mask + additional bitmask for IRQ edge/level), Microsoft
	     *      Windows only supports the 2 byte version.
	     *
	     *      Windows 2000 apparently does not like the 3 byte version and it's IDE driver will fail
	     *      to detect the IDE ATA drive it booted from. Meaning, for some reason it will only
	     *      probe the ATA drive like a CD-ROM drive and then give up without ever checking for an
	     *      ATA device. Weird. */
            tmp[i+0] = (4 << 3) | 2;        /* IRQ resource */
            host_writew(tmp+i+1,1 << IRQ);
            i += 2+1;
        }

        tmp[i+0] = 0x79;                /* END TAG */
        tmp[i+1] = 0x00;
        i += 2;
        /*-------------possible-----------*/
        tmp[i+0] = 0x79;                /* END TAG */
        tmp[i+1] = 0x00;
        i += 2;
        /*-------------compatible---------*/
        tmp[i+0] = 0x79;                /* END TAG */
        tmp[i+1] = 0x00;
        i += 2;

        if (!ISAPNP_RegisterSysDev(tmp,i))
            LOG_MSG("ISAPNP register failed\n");
    }
}

void IDEController::install_io_port(){
    if (IS_PC98_ARCH)
        return;

    if (base_io != 0) {
        for (unsigned int i=0;i < 8;i++) {
            WriteHandler[i].Install(base_io+i,ide_baseio_w,IO_MA);
            ReadHandler[i].Install(base_io+i,ide_baseio_r,IO_MA);
        }
    }

    if (alt_io != 0) {
        WriteHandlerAlt[0].Install(alt_io,ide_altio_w,IO_MA);
        ReadHandlerAlt[0].Install(alt_io,ide_altio_r,IO_MA);

        /* the floppy controller might take port 0x3F7.
         * don't claim it if so */
        if (alt_io == 0x3F6 && fdc_takes_port_3F7()) {
            LOG_MSG("IDE: Not registering port 3F7h, FDC will occupy it.\n");
        }
        else {
            WriteHandlerAlt[1].Install(alt_io+1u,ide_altio_w,IO_MA);
            ReadHandlerAlt[1].Install(alt_io+1u,ide_altio_r,IO_MA);
        }
    }
}

IDEController::~IDEController() {
    unsigned int i;

    for (i=0;i < 2;i++) {
        if (device[i] != NULL) {
            delete device[i];
            device[i] = NULL;
        }
    }
}

static void IDE_PC98_Select(Bitu val) {
    val &= 1;
    pc98_ide_select = val;
    // TODO: IRQ raise by signal
}

static void ide_pc98ctlio_w(Bitu port,Bitu val,Bitu iolen) {
    (void)iolen;

    switch (port & 7) {
        case 0:     // 430h
            // ???
            break;
        case 2:     // 432h
            if (val & 0x80) {
                // test write?
            }
            else {
                IDE_PC98_Select(val & 1);
            }
            break;
        case 5:     // 435h
            // ???
            break;
    }
}

static Bitu ide_pc98ctlio_r(Bitu port,Bitu iolen) {
    (void)iolen;

    switch (port & 7) {
        case 0:     // 430h
            return pc98_ide_select;
        case 2:     // 432h
            return pc98_ide_select;
        case 5:     // 435h
            {
                Bitu bf = ~0ul;
                if (idecontroller[0] != NULL)
                    bf &= ~(1u << 0u);
                if (idecontroller[1] != NULL)
                    bf &= ~(1u << 1u);

                return bf;
            }
    }

    return ~0ul;
}

static void ide_altio_w(Bitu port,Bitu val,Bitu iolen) {
    IDEController *ide = match_ide_controller(port);
    if (ide == NULL) {
        LOG_MSG("WARNING: port read from I/O port not registered to IDE, yet callback triggered\n");
        return;
    }

    if (!ide->enable_pio32 && iolen == 4) {
        ide_altio_w(port,val&0xFFFF,2);
        ide_altio_w(port+2u,val>>16u,2);
        return;
    }
    else if (ide->ignore_pio32 && iolen == 4)
        return;

    if (IS_PC98_ARCH)
        port = (port >> 1) & 1;
    else
        port &= 1;

    if (port == 0) {/*3F6*/
        ide->interrupt_enable = (val&2u)?0:1;
        ide->hob = (val&0x80u) != 0;
        if (IS_PC98_ARCH)
            PC98_IDE_UpdateIRQ();
        else
            ide->check_device_irq();

        if ((val&4) && !ide->host_reset) {
            if (ide->device[0]) ide->device[0]->host_reset_begin();
            if (ide->device[1]) ide->device[1]->host_reset_begin();
            ide->host_reset=1;
        }
        else if (!(val&4) && ide->host_reset) {
            if (ide->device[0]) ide->device[0]->host_reset_complete();
            if (ide->device[1]) ide->device[1]->host_reset_complete();
            ide->host_reset=0;
        }
    }
}

static Bitu ide_altio_r(Bitu port,Bitu iolen) {
    IDEController *ide = match_ide_controller(port);
    IDEDevice *dev;

    if (ide == NULL) {
        LOG_MSG("WARNING: port read from I/O port not registered to IDE, yet callback triggered\n");
        return ~(0UL);
    }

    if (!ide->enable_pio32 && iolen == 4)
        return ide_altio_r(port,2) + (ide_altio_r(port+2u,2) << 16u);
    else if (ide->ignore_pio32 && iolen == 4)
        return ~0ul;

    dev = ide->device[ide->select];

    if (IS_PC98_ARCH)
        port = (port >> 1) & 1;
    else
        port &= 1;

    if (port == 0)/*3F6(R) status, does NOT clear interrupt*/
        return (dev != NULL) ? dev->status : 0x00;
    else /*3F7(R) Drive Address Register*/
        return 0x80u|(ide->select==0?0u:1u)|(ide->select==1?0u:2u)|
            ((dev != NULL) ? (((dev->drivehead&0xFu)^0xFu) << 2u) : 0x3Cu);

    return ~(0UL);
}

static Bitu ide_baseio_r(Bitu port,Bitu iolen) {
    IDEController *ide = match_ide_controller(port);
    IDEDevice *dev;
    Bitu ret = ~0ul;

    if (ide == NULL) {
        LOG_MSG("WARNING: port read from I/O port not registered to IDE, yet callback triggered\n");
        return ~(0UL);
    }

    if (!ide->pio32() && iolen == 4)
        return ide_baseio_r(port,2) + (ide_baseio_r(port+2,2) << 16);
    else if (ide->ignore_pio32 && iolen == 4)
        return ~0ul;

    dev = ide->device[ide->select];

    if (IS_PC98_ARCH)
        port = (port >> 1) & 7;
    else
        port &= 7;

    /* ATA-1 Section 7.2.13 Status Register: BSY (Busy) bit.
     *
     * BSY(Busy) is set whenever the drive has access to the Command Block Registers.
     * The host should not access the Command Block Register when BSY=1. When BSY=1,
     * a read of any Command Block Register shall return the contents of the Status
     * Register. */
    if (dev != NULL && (dev->status & IDE_STATUS_BUSY))
        port = 7;

    switch (port) {
        case 0: /* 1F0 */
            ret = (dev != NULL) ? dev->data_read(iolen) : 0xFFFFFFFFUL;
            break;
        /* with HOB set in the device control register, the previous contents (LBA48 high order bytes) are read */
        case 1: /* 1F1 */
            ret = (dev != NULL) ? (ide->hob ? dev->hob_feature : (dev->feature & 0xFFu)) : 0x00;
            break;
        case 2: /* 1F2 */
            ret = (dev != NULL) ? (ide->hob ? dev->hob_count : (dev->count & 0xFFu)) : 0x00;
            break;
        case 3: /* 1F3 */
            ret = (dev != NULL) ? (ide->hob ? dev->hob_lba[0] : (dev->lba[0] & 0xFFu)) : 0x00;
            break;
        case 4: /* 1F4 */
            ret = (dev != NULL) ? (ide->hob ? dev->hob_lba[1] : (dev->lba[1] & 0xFFu)) : 0x00;
            break;
        case 5: /* 1F5 */
            ret = (dev != NULL) ? (ide->hob ? dev->hob_lba[2] : (dev->lba[2] & 0xFFu)) : 0x00;
            break;
        case 6: /* 1F6 */
            ret = (dev != NULL) ? dev->drivehead : 0x00;
            break;
        case 7: /* 1F7 */
            /* reading this port clears the device pending IRQ */
            if (dev && !(dev->status & IDE_STATUS_BUSY))
                dev->lower_irq();

            ret = (dev != NULL) ? dev->status : 0x00;
            ide->check_device_irq();
            break;
    }

#if 0
    if (ide == idecontroller[1])
        LOG_MSG("IDE: baseio read port %u ret %02x\n",(unsigned int)port,(unsigned int)ret);
#endif

    return ret;
}

static void ide_baseio_w(Bitu port,Bitu val,Bitu iolen) {
    IDEController *ide = match_ide_controller(port);
    IDEDevice *dev;

    if (ide == NULL) {
        LOG_MSG("WARNING: port read from I/O port not registered to IDE, yet callback triggered\n");
        return;
    }

    if (!ide->pio32() && iolen == 4) {
        ide_baseio_w(port,val&0xFFFF,2);
        ide_baseio_w(port+2,val>>16,2);
        return;
    }
    else if (ide->ignore_pio32 && iolen == 4)
        return;

    dev = ide->device[ide->select];

    if (IS_PC98_ARCH)
        port = (port >> 1) & 7;
    else
        port &= 7;

    /* ignore I/O writes if the controller is busy */
    if (dev) {
        if (dev->status & IDE_STATUS_BUSY) {
            if (port == 6 && ((val>>4)&1) == ide->select) {
                /* some MS-DOS drivers like ATAPICD.SYS are just very pedantic about writing to port +6 to ensure the right drive is selected */
                return;
            }
            else {
                LOG_MSG("W-%03X %02X BUSY DROP [DEV]\n",(int)(port+ide->base_io),(int)val);
                return;
            }
        }
    }

#if 0
    if (ide == idecontroller[1])
        LOG_MSG("IDE: baseio write port %u val %02x\n",(unsigned int)port,(unsigned int)val);
#endif

    if (port >= 1 && port <= 5 && dev && !dev->allow_writing) {
        LOG_MSG("IDE WARNING: Write to port %u val %02x when device not ready to accept writing\n",
            (unsigned int)port,(unsigned int)val);
    }

    /* writing a command block register clears HOB */
    if (port >= 1 && port <= 6) ide->hob = false;

    /* The command block registers are written to both devices, the selected one only decides which
     * device answers reads. Each keeps the previous contents of the register for LBA48 commands. */
    if (port >= 1 && port <= 5) {
        for (unsigned int d=0;d < 2;d++) {
            IDEDevice *wd = ide->device[d];
            if (wd == NULL || !wd->allow_writing) continue;
            if (wd->status & IDE_STATUS_BUSY) continue;

            switch (port) {
                case 1: wd->hob_feature = (uint8_t)wd->feature; wd->feature = val & 0xFFu; break;
                case 2: wd->hob_count = (uint8_t)wd->count; wd->count = val & 0xFFu; break;
                case 3: wd->hob_lba[0] = (uint8_t)wd->lba[0]; wd->lba[0] = val & 0xFFu; break;
                case 4: wd->hob_lba[1] = (uint8_t)wd->lba[1]; wd->lba[1] = val & 0xFFu; break;
                case 5: wd->hob_lba[2] = (uint8_t)wd->lba[2]; wd->lba[2] = val & 0xFFu; break;
            }
        }
        return;
    }

    switch (port) {
        case 0: /* 1F0 */
            if (dev) dev->data_write(val,iolen); /* <- TODO: what about 32-bit PIO modes? */
            break;
        case 6: /* 1F6 */
            if (((val>>4)&1) != ide->select) {
                /* update select pointer if bit 4 changes.
                   also emulate IDE busy state when changing drives */
                if (dev) dev->deselect();
                ide->select = (val>>4)&1;
                dev = ide->device[ide->select];
                if (dev) dev->select(val,1);
            }
            else if (dev) {
                dev->select(val,0);
            }

            /* the other device latches the register too */
            {
                IDEDevice *od = ide->device[ide->select ^ 1u];
                if (od != NULL && od->allow_writing && !(od->status & IDE_STATUS_BUSY)) od->drivehead = (uint8_t)val;
            }

            ide->check_device_irq();
            break;
        case 7: /* 1F7 */
            /* EXECUTE DEVICE DIAGNOSTIC is carried out by both devices, whichever is selected */
            if (val == 0x90) {
                if (ide->device[0]) ide->device[0]->execute_device_diagnostic();
                if (ide->device[1]) ide->device[1]->execute_device_diagnostic();
                /* device 0 reports, including whether device 1 passed (bit 7 clear) */
                if (ide->device[0]) {
                    ide->device[0]->feature = 0x01;
                    ide->device[0]->raise_irq();
                }
                else if (ide->device[1]) {
                    ide->device[1]->raise_irq();
                }
                break;
            }
            if (dev) dev->writecommand(val);
            break;
    }
}

static void IDE_BM_Destroy();

static void IDE_Destroy(Section* sec) {
    (void)sec;//UNUSED
    IDE_BM_Destroy();
    for (unsigned int i=0;i < MAX_DRIVE_CONTROLLERS;i++) {
        if (idecontroller[i] != NULL) {
            delete idecontroller[i];
            idecontroller[i] = NULL;
        }
    }

    init_ide = 0;
}

/* hardware reset of the machine: the drives see their RESET- signal */
static void IDE_OnVMReset(Section *sec) {
    (void)sec;
    for (unsigned int i=0;i < MAX_IDE_CONTROLLERS;i++) {
        IDEController *c = idecontroller[i];
        if (c == NULL) continue;
        for (unsigned int d=0;d < 2;d++) {
            if (c->device[d] != NULL && c->device[d]->type == IDE_TYPE_HDD)
                static_cast<IDEATADevice*>(c->device[d])->hardware_reset();
        }
    }
}

static void IDE_Init(Section* sec,unsigned char ide_interface) {
    Section_prop *section=static_cast<Section_prop *>(sec);
    IDEController *ide;

    assert(ide_interface < MAX_IDE_CONTROLLERS);

    if (IS_PC98_ARCH && ide_interface >= 2)
        return;

    if (!section->Get_bool("enable"))
        return;

    if (!init_ide) {
        AddExitFunction(AddExitFunctionFuncPair(IDE_Destroy));
        AddVMEventFunction(VM_EVENT_RESET,AddVMEventFunctionFuncPair(IDE_OnVMReset));
        init_ide = 1;
    }

    LOG(LOG_MISC,LOG_DEBUG)("Initializing IDE controller %u",ide_interface);

    if (idecontroller[ide_interface] != NULL) {
        delete idecontroller[ide_interface];
        idecontroller[ide_interface] = NULL;
    }

    ide = idecontroller[ide_interface] = new IDEController(sec,ide_interface);
    ide->install_io_port();

    /* PCI bus master IDE function: configured with the primary controller, serves primary and secondary.
     * It goes on the PCI bus at power-on, when the PCI bus emulation is set up. */
    if (ide_interface == 0) {
        const std::string t = section->Get_string("pci bus master");
        ide_bm_type = IS_PC98_ARCH ? 0 : (t == "piix4" ? 2 : (t == "piix3" ? 1 : 0));
        if (!init_ide_bm) {
            AddVMEventFunction(VM_EVENT_POWERON,AddVMEventFunctionFuncPair(IDE_BM_OnPowerOn));
            init_ide_bm = true;
        }
        if (PCI_IsInitialized()) IDE_BM_Create(false);
    }
    else if (ide_interface == 1 && ide_busmaster != NULL && ide->base_io == IDE_default_bases[1]) {
        ide->bm = ide_busmaster;
    }

    PIC_SetIRQMask((unsigned int)ide->IRQ,false);
}

void IDE_Primary_Init(Section *sec) {
    IDE_Init(sec,0);
}

void IDE_Secondary_Init(Section *sec) {
    IDE_Init(sec,1);
}

void IDE_Tertiary_Init(Section *sec) {
    IDE_Init(sec,2);
}

void IDE_Quaternary_Init(Section *sec) {
    IDE_Init(sec,3);
}

void IDE_Quinternary_Init(Section *sec) {
    IDE_Init(sec,4);
}

void IDE_Sexternary_Init(Section *sec) {
    IDE_Init(sec,5);
}

void IDE_Septernary_Init(Section *sec) {
    IDE_Init(sec,6);
}

void IDE_Octernary_Init(Section *sec) {
    IDE_Init(sec,7);
}

const char *ide_names[MAX_IDE_CONTROLLERS] = {
    "ide, primary",
    "ide, secondary",
    "ide, tertiary",
    "ide, quaternary",
    "ide, quinternary",
    "ide, sexternary",
    "ide, septernary",
    "ide, octernary"
};
void (*ide_inits[MAX_IDE_CONTROLLERS])(Section *) = {
    &IDE_Primary_Init,
    &IDE_Secondary_Init,
    &IDE_Tertiary_Init,
    &IDE_Quaternary_Init,
    &IDE_Quinternary_Init,
    &IDE_Sexternary_Init,
    &IDE_Septernary_Init,
    &IDE_Octernary_Init
};

IO_ReadHandleObject  PC98_ReadHandler[8], PC98_ReadHandlerAlt[2], PC98_ReadHandlerSel[3];
IO_WriteHandleObject PC98_WriteHandler[8],PC98_WriteHandlerAlt[2],PC98_WriteHandlerSel[3];

void PC98_IDE_UpdateIRQ(void) {
    if (IS_PC98_ARCH) {
        bool raise = false;
        IDEController *ide = match_ide_controller(0);
        if (ide != NULL)
            raise = ide->irq_pending && ide->interrupt_enable;

        if (raise)
            PIC_ActivateIRQ(9);
        else
            PIC_DeActivateIRQ(9);
    }
}

void IDE_OnReset(Section *sec) {
    if ((bootguest||(use_quick_reboot&&!bootvm))&&bootdrive>=0) return;
    (void)sec;//UNUSED

    for (size_t i=0;i < MAX_IDE_CONTROLLERS;i++) ide_inits[i](control->GetSection(ide_names[i]));

    if (IS_PC98_ARCH) {//TODO: Only if any IDE interfaces are enabled
        for (size_t i=0;i < 8;i++) {
            PC98_WriteHandler[i].Uninstall();
            PC98_ReadHandler[i].Uninstall();
            PC98_WriteHandler[i].Install(0x640+(i*2),ide_baseio_w,IO_MA);
            PC98_ReadHandler[i].Install(0x640+(i*2),ide_baseio_r,IO_MA);
        }

        for (size_t i=0;i < 2;i++) {
            PC98_WriteHandlerAlt[i].Uninstall();
            PC98_ReadHandlerAlt[i].Uninstall();
        }

        PC98_WriteHandlerAlt[0].Install(0x74C,ide_altio_w,IO_MA);
        PC98_ReadHandlerAlt[0].Install(0x74C,ide_altio_r,IO_MA);

        PC98_WriteHandlerAlt[1].Install(0x74E,ide_altio_w,IO_MA);
        PC98_ReadHandlerAlt[1].Install(0x74E,ide_altio_r,IO_MA);

        for (size_t i=0;i < 3;i++) {
            PC98_WriteHandlerSel[i].Uninstall();
            PC98_ReadHandlerSel[i].Uninstall();
        }

        PC98_WriteHandlerSel[0].Install(0x430,ide_pc98ctlio_w,IO_MA);
        PC98_ReadHandlerSel[0].Install(0x430,ide_pc98ctlio_r,IO_MA);

        PC98_WriteHandlerSel[1].Install(0x432,ide_pc98ctlio_w,IO_MA);
        PC98_ReadHandlerSel[1].Install(0x432,ide_pc98ctlio_r,IO_MA);

        PC98_WriteHandlerSel[2].Install(0x435,ide_pc98ctlio_w,IO_MA);
        PC98_ReadHandlerSel[2].Install(0x435,ide_pc98ctlio_r,IO_MA);
    }
}

void IDE_Init() {
    LOG(LOG_MISC,LOG_DEBUG)("Initializing IDE controllers");

    AddVMEventFunction(VM_EVENT_RESET,AddVMEventFunctionFuncPair(IDE_OnReset));
}

void BIOS_Post_register_IDE() {
    for (size_t i=0;i < MAX_IDE_CONTROLLERS;i++) {
        if (idecontroller[i] != NULL)
            idecontroller[i]->register_isapnp();
    }
    /* drives on the bus master IDE controller are set up for DMA */
    IDE_BM_BiosSetup();
}

/* ---- the Drive menu: CD-ROM drives without a drive letter, and all USB drives ---- */

const std::vector<IDEMenuPlace> &IDE_MenuPlaces(void) {
	static std::vector<IDEMenuPlace> places;

	if (places.empty()) {
		auto add = [](const char *kind,const std::string &spec,const std::string &opts,int index,bool slave) {
			IDEMenuPlace p;
			p.name = std::string(kind) + "Drive" + opts;
			p.text = std::string(kind) + " " + opts;
			p.spec = spec;
			p.opts = opts;
			p.index = index;
			p.slave = slave;
			places.push_back(p);
		};

		for (int i=0;i < MAX_IDE_CONTROLLERS * 2;i++)
			add("IDE","ide",std::to_string(i / 2 + 1) + (i & 1 ? "s" : "m"),i / 2,(i & 1) != 0);
		for (int id=0;id < SCSI_MAX_TARGETS;id++)
			if (SCSI_ValidDriveID(id)) add("SCSI","scsi",std::to_string(id),IDE_SCSI_INDEX(id),IDE_SCSI_SLAVE(id));
		for (int port=0;port < SATA_MAX_PORTS;port++)
			add("SATA","sata",std::to_string(port),IDE_SATA_INDEX(port),false);
		for (int place=0;place < IDE_USB_CONTROLLERS;place++)
			add("USB","usb",std::to_string(place / USB_MAX_PORTS + 1) + ":" + std::to_string(place % USB_MAX_PORTS + 1),IDE_USB_INDEX(place),false);
	}

	return places;
}

const IDEMenuPlace *IDE_MenuPlaceOf(const std::string &item) {
	const std::string name = item.substr(0,item.find('_'));
	for (const auto &p : IDE_MenuPlaces()) if (p.name == name) return &p;
	return NULL;
}

/* the commands that can be used with such a drive */
static bool ide_menu_command(const std::string &command) {
	return command == "mountimg" || command == "mountimgs" || command == "unmount" || command == "swap";
}

static bool usb_menu_command(const std::string &command) {
	return command == "usbunplug" || command == "usbplug";
}

bool IDE_MenuPlaceHas(const IDEMenuPlace &place,const std::string &command) {
	if (usb_menu_command(command)) return place.spec == "usb";
	/* those of IDE have all commands of a drive letter, the language files have translations of them */
	return place.spec == "ide" || ide_menu_command(command);
}

static void ide_menu_enable(const IDEMenuPlace &place) {
	IDEController *c = idecontroller[place.index];
	IDEDevice *dev = c != NULL ? c->device[place.slave ? 1 : 0] : NULL;
	IDEATAPICDROMDevice *cdrom = (dev != NULL && dev->type == IDE_TYPE_CDROM) ? dynamic_cast<IDEATAPICDROMDevice*>(dev) : NULL;

	if (!mainMenu.item_exists(place.name)) return;
	const bool usb = place.spec == "usb";
	const bool disc_menu = cdrom != NULL && !cdrom->mscdex; /* else the disc is changed in the menu of the drive letter */
	mainMenu.get_item(place.name).hide(usb ? dev == NULL : !disc_menu).refresh_item(mainMenu);
	for (size_t i=0;drive_opts[i][0] != NULL;i++) {
		const std::string name = place.name + "_" + drive_opts[i][0];
		if (strcmp(drive_opts[i][1],"--") == 0 || !mainMenu.item_exists(name)) continue;
		if (usb_menu_command(drive_opts[i][0])) {
			const bool unplugged = USB_DriveUnplugged(place.index - IDE_USB_FIRST);
			mainMenu.get_item(name).enable(dev != NULL && unplugged == !strcmp(drive_opts[i][0],"usbplug")).refresh_item(mainMenu);
			continue;
		}
		if (usb) mainMenu.get_item(name).hide(!disc_menu);
		mainMenu.get_item(name).enable(cdrom != NULL && ide_menu_command(drive_opts[i][0])).refresh_item(mainMenu);
	}
}

void DOS_EnableDriveIDEMenu(unsigned int idx,unsigned char ms) {
	for (const auto &p : IDE_MenuPlaces())
		if ((unsigned int)p.index == idx && p.slave == (ms != 0)) ide_menu_enable(p);
}

void DOS_EnableDriveIDEMenuAll(void) {
	for (const auto &p : IDE_MenuPlaces()) ide_menu_enable(p);
}

/* ------------------------------------------------------------------------------------------
 * SCSI hard disk: the direct access device commands of SCSI-2
 *
 * Not there: FORMAT UNIT (a real drive erases the disk), the buffer commands, linked and queued commands, defects.
 * ------------------------------------------------------------------------------------------ */

#define SCSI_HD_CHUNK_SECTORS 128u  /* the most data in one part: the buffer of the drive */

void SCSIDiskDevice::set_sense(uint8_t key,uint8_t asc,uint8_t ascq) {
    memset(ssense,0,sizeof(ssense));
    ssense[0] = 0x70;
    ssense[2] = key;
    ssense[7] = 10;
    ssense[12] = asc;
    ssense[13] = ascq;
}

void SCSIDiskDevice::good() {
    good(PIC_FullIndex() + (instant ? 0 : IDE_HD_COMMAND_MS));
}

void SCSIDiskDevice::fail(uint8_t key,uint8_t asc,uint8_t ascq) {
    good();
    check = true;
    set_sense(key,asc,ascq);
}

/* the answer is in xfer, the host wants up to this many bytes */
void SCSIDiskDevice::data_in(size_t allocated) {
    good();
    if (xfer.size() > allocated) xfer.resize(allocated);
    if (!xfer.empty()) next = SCSIPhase::DataIn;
}

void SCSIDiskDevice::data_out(size_t len) {
    good();
    xfer.assign(len,0);
    if (len != 0) next = SCSIPhase::DataOut;
}

void SCSIDiskDevice::delayed_command() {
    if (phase != SCSIPhase::Busy) return;
    if (next == SCSIPhase::DataIn && xfer_left != 0) {
        /* the sectors came off the disk */
        imageDisk *disk = getBIOSdisk();
        const uint32_t n = (std::min)(xfer_left,SCSI_HD_CHUNK_SECTORS);
        xfer.assign((size_t)n * 512u,0);
        for (uint32_t i=0;i < n;i++) {
            if (disk == NULL || disk->Read_AbsoluteSector((uint32_t)(xfer_lba + i),xfer.data() + i * 512u) != Int13Status::NoError) {
                set_sense(0x03,0x11,0x00); /* medium error, unrecovered read error */
                check = true;
                xfer_left = 0;
                xfer.resize(i * 512u);
                if (i == 0) next = SCSIPhase::Status;
                break;
            }
        }
    }
    phase = next;
    controller->scsi->TargetReady(controller->scsi_id(this));
}

/* start on the next part of READ or WRITE */
void SCSIDiskDevice::next_sectors() {
    const double now = PIC_FullIndex();
    const uint32_t n = (std::min)(xfer_left,SCSI_HD_CHUNK_SECTORS);

    if (scdb[0] == 0x08 || scdb[0] == 0x28 || scdb[0] == 0xA8) {
        then(SCSIPhase::DataIn,bios_access(xfer_lba,n,IDEBiosDiskOp::Read,now));
    }
    else {
        xfer.assign((size_t)n * 512u,0);
        then(SCSIPhase::DataOut,now + (instant ? 0 : IDE_HD_COMMAND_MS));
    }
}

void SCSIDiskDevice::scsi_data_done() {
    const double now = PIC_FullIndex();

    switch (scdb[0]) {
        case 0x08: case 0x28: case 0xA8: /* READ */
            if (xfer_left == 0) { phase = SCSIPhase::Status; return; } /* it ended with an error */
            {
                const uint32_t n = (uint32_t)(xfer.size() / 512u);
                xfer_lba += n;
                xfer_left -= n;
            }
            if (xfer_left != 0) next_sectors();
            else phase = SCSIPhase::Status;
            return;
        case 0x0A: case 0x2A: case 0xAA: case 0x2E: { /* WRITE, WRITE AND VERIFY */
            imageDisk *disk = getBIOSdisk();
            const uint32_t n = (uint32_t)(xfer.size() / 512u);
            for (uint32_t i=0;i < n;i++) {
                if (disk == NULL || disk->Write_AbsoluteSector((uint32_t)(xfer_lba + i),xfer.data() + i * 512u) != Int13Status::NoError) {
                    xfer_left = 0;
                    fail(0x03,0x0C,0x00); /* medium error, write error */
                    return;
                }
            }
            /* without the write cache only the end of the command waits for the disk */
            const bool cache = write_cache;
            if (n < xfer_left) write_cache = true;
            double done = bios_access(xfer_lba,n,IDEBiosDiskOp::Write,now);
            write_cache = cache;
            xfer_lba += n;
            xfer_left -= n;
            if (xfer_left != 0) {
                next_sectors();
                if (done > now) then(SCSIPhase::DataOut,done);
                return;
            }
            /* force unit access, verify: the command ends when the data are on the disk */
            const bool verify = scdb[0] == 0x2E;
            if ((verify || (scdb[0] != 0x0A && (scdb[1] & 0x08))) && !instant) {
                if (done < mech_free_at) done = mech_free_at;
                if (verify) mech_free_at = done += rev_ms;
            }
            good(done);
            return;
        }
        case 0x15: mode_select(false); return;
        case 0x55: mode_select(true); return;
        default: phase = SCSIPhase::Status; return;
    }
}

void SCSIDiskDevice::scsi_abort() {
    PIC_RemoveSpecificEvents(IDE_DelayedCommand,IDEEventPack(controller->interface_index,slave ? 1u : 0u).get());
    phase = next = SCSIPhase::Status;
    check = false;
    xfer.clear();
    xfer_left = 0;
}

void SCSIDiskDevice::scsi_reset() {
    scsi_abort();
    set_sense(0,0,0);
    write_cache = true;
}

void SCSIDiskDevice::mode_sense(bool ten) {
    const uint8_t code = scdb[2] & 0x3F;
    const unsigned int pc = scdb[2] >> 6u;  /* 0 = current, 1 = what can be changed, 2 = default, 3 = saved values */
    const size_t head = ten ? 8u : 4u,bd = (scdb[1] & 0x08) ? 0u : 8u;
    const imageDisk *disk = getBIOSdisk();
    const uint32_t g_heads = (disk != NULL && disk->heads != 0) ? disk->heads : 16u;
    const uint32_t g_sects = (disk != NULL && disk->sectors != 0) ? disk->sectors : 63u;
    const uint32_t g_cyls = (uint32_t)(LBA / ((uint64_t)g_heads * g_sects));
    bool found = false;

    if (pc == 3) { fail(0x05,0x39,0x00); return; } /* saving parameters not supported */

    xfer.assign(head + bd,0);
    const auto page = [&](uint8_t n,uint8_t len) -> uint8_t* {
        if (code != n && code != 0x3F) return NULL;
        found = true;
        const size_t at = xfer.size();
        xfer.resize(at + 2u + len,0);
        xfer[at] = n;
        xfer[at + 1u] = len;
        return &xfer[at];
    };
    uint8_t *p;

    page(0x01,0x0A); /* error recovery */
    page(0x02,0x0E); /* disconnect-reconnect */
    if ((p = page(0x03,0x16)) != NULL && pc != 1) { /* format */
        p[3] = 1;                               /* tracks per zone */
        p[10] = (uint8_t)(g_sects >> 8u);
        p[11] = (uint8_t)g_sects;
        p[12] = 0x02;                           /* 512 bytes per sector */
        p[15] = 1;                              /* interleave */
        p[20] = 0x40;                           /* hard sectored */
    }
    if ((p = page(0x04,0x16)) != NULL && pc != 1) { /* geometry */
        p[2] = (uint8_t)(g_cyls >> 16u);
        p[3] = (uint8_t)(g_cyls >> 8u);
        p[4] = (uint8_t)g_cyls;
        p[5] = (uint8_t)g_heads;
        p[20] = (uint8_t)((unsigned int)rpm >> 8u);
        p[21] = (uint8_t)(unsigned int)rpm;
    }
    if ((p = page(0x08,0x0A)) != NULL) { /* caching: the write cache can be turned off */
        if (pc != 0 || write_cache) p[2] = 0x04;
    }
    if (!found) { xfer.clear(); fail(0x05,0x24,0x00); return; }

    if (ten) {
        xfer[0] = (uint8_t)((xfer.size() - 2u) >> 8u);
        xfer[1] = (uint8_t)(xfer.size() - 2u);
        xfer[3] = 0x10;                         /* force unit access is supported */
        xfer[7] = (uint8_t)bd;
    }
    else {
        xfer[0] = (uint8_t)(xfer.size() - 1u);
        xfer[2] = 0x10;
        xfer[3] = (uint8_t)bd;
    }
    if (bd != 0) {
        const uint32_t blocks = LBA > 0xFFFFFFu ? 0u : (uint32_t)LBA;
        xfer[head + 1u] = (uint8_t)(blocks >> 16u);
        xfer[head + 2u] = (uint8_t)(blocks >> 8u);
        xfer[head + 3u] = (uint8_t)blocks;
        xfer[head + 6u] = 0x02;
    }
    data_in(ten ? (((size_t)scdb[7] << 8u) | scdb[8]) : scdb[4]);
}

void SCSIDiskDevice::mode_select(bool ten) {
    const size_t head = ten ? 8u : 4u;
    if (xfer.size() < head) { fail(0x05,0x1A,0x00); return; } /* parameter list length */
    size_t at = head + (ten ? (((size_t)xfer[6] << 8u) | xfer[7]) : xfer[3]);

    while (at + 2u <= xfer.size()) {
        const size_t len = xfer[at + 1u];
        if (at + 2u + len > xfer.size()) { fail(0x05,0x1A,0x00); return; }
        if ((xfer[at] & 0x3F) == 0x08 && len >= 1) write_cache = (xfer[at + 2u] & 0x04) != 0;
        at += 2u + len;
    }
    /* what is still in the cache is written before the command ends */
    const double now = PIC_FullIndex() + (instant ? 0 : IDE_HD_COMMAND_MS);
    good((!write_cache && mech_free_at > now) ? mech_free_at : now);
}

void SCSIDiskDevice::scsi_command(const uint8_t *c) {
    const double now = PIC_FullIndex();

    memcpy(scdb,c,sizeof(scdb));
    xfer.clear();
    xfer_left = 0;
    check = false;
    if (c[0] != 0x03) set_sense(0,0,0);

    uint64_t lba = 0;
    uint32_t n = 0;
    switch (c[0] >> 5u) {
        case 0:
            lba = ((uint32_t)(c[1] & 0x1Fu) << 16u) | ((uint32_t)c[2] << 8u) | c[3];
            n = c[4] != 0 ? c[4] : 256u;
            break;
        case 5:
            lba = ((uint32_t)c[2] << 24u) | ((uint32_t)c[3] << 16u) | ((uint32_t)c[4] << 8u) | c[5];
            n = ((uint32_t)c[6] << 24u) | ((uint32_t)c[7] << 16u) | ((uint32_t)c[8] << 8u) | c[9];
            break;
        default:
            lba = ((uint32_t)c[2] << 24u) | ((uint32_t)c[3] << 16u) | ((uint32_t)c[4] << 8u) | c[5];
            n = ((uint32_t)c[7] << 8u) | c[8];
            break;
    }

    switch (c[0]) {
        case 0x00: /* TEST UNIT READY */
        case 0x1D: /* SEND DIAGNOSTIC */
        case 0x1E: /* PREVENT ALLOW MEDIUM REMOVAL */
            good();
            return;
        case 0x01: /* REZERO UNIT */
            good(bios_access(0,1,IDEBiosDiskOp::Recalibrate,now));
            return;
        case 0x03: /* REQUEST SENSE */
            if (ssense[0] == 0) set_sense(0,0,0);
            xfer.assign(ssense,ssense + sizeof(ssense));
            set_sense(0,0,0);
            data_in(c[4]);
            return;
        case 0x12: { /* INQUIRY */
            if (c[1] & 0x01) { fail(0x05,0x24,0x00); return; } /* no vital product data */
            static const char id[] = "DOSBox-XSCSI HARD DISK  1.00";
            xfer.assign(36,0);
            xfer[2] = xfer[3] = 0x02; /* SCSI-2 */
            xfer[4] = 31;
            memcpy(&xfer[8],id,28);
            if (controller->usb()) memcpy(&xfer[16],"USB ",4);
            data_in(c[4]);
            return;
        }
        case 0x08: case 0x28: case 0xA8: /* READ */
        case 0x0A: case 0x2A: case 0xAA: case 0x2E: /* WRITE, WRITE AND VERIFY */
            if (lba + n > LBA) { fail(0x05,0x21,0x00); return; } /* address out of range */
            if (n == 0) { good(); return; }
            xfer_lba = lba;
            xfer_left = n;
            next_sectors();
            return;
        case 0x2F: /* VERIFY */
            if (c[1] & 0x02) { fail(0x05,0x24,0x00); return; } /* comparing with data from the host */
            if (lba + n > LBA) { fail(0x05,0x21,0x00); return; }
            good(n != 0 ? bios_access(lba,n,IDEBiosDiskOp::Verify,now) : now);
            return;
        case 0x0B: case 0x2B: /* SEEK */
            if (lba >= LBA) { fail(0x05,0x21,0x00); return; }
            good(bios_access(lba,1,IDEBiosDiskOp::Seek,now));
            return;
        case 0x25: { /* READ CAPACITY */
            const uint32_t last = LBA > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)(LBA - 1u);
            xfer = { (uint8_t)(last >> 24u),(uint8_t)(last >> 16u),(uint8_t)(last >> 8u),(uint8_t)last,0,0,0x02,0 };
            data_in(8);
            return;
        }
        case 0x1B: /* START STOP UNIT: a stopped disk spins up again when it is used */
            if (c[4] & 0x01) {
                const double up = spin_up(now);
                good((c[1] & 0x01) || up < now ? now : up);
            }
            else {
                good(mech_free_at > now ? mech_free_at : now);
                spin_down(now,false);
            }
            return;
        case 0x35: /* SYNCHRONIZE CACHE */
            good(mech_free_at > now ? mech_free_at : now);
            return;
        case 0x1A: mode_sense(false); return;
        case 0x5A: mode_sense(true); return;
        case 0x15: data_out(c[4]); return;
        case 0x55: data_out(((size_t)c[7] << 8u) | c[8]); return;
        default:
            LOG(LOG_MISC,LOG_DEBUG)("SCSI: hard disk command %02Xh is not supported",c[0]);
            fail(0x05,0x20,0x00); /* illegal request, invalid operation code */
            return;
    }
}

/* ------------------------------------------------------------------------------------------
 * SCSI bus (scsi.h): packet commands from a SCSI host adapter
 * ------------------------------------------------------------------------------------------ */

/* where the drive with this ID is: on the SCSI bus, or on a USB port (usb.h) */
static unsigned int scsi_drive_pk(unsigned int id) {
    if (id >= SCSI_MAX_TARGETS) return IDEEventPack(IDE_USB_FIRST + id - SCSI_MAX_TARGETS,0).get();
    return IDEEventPack(MAX_IDE_CONTROLLERS + id / 2u,id & 1u).get();
}

static IDEDevice *scsi_device(unsigned int id) {
    const IDEEventPack at(scsi_drive_pk(id));
    IDEController *c = at.interface() < MAX_DRIVE_CONTROLLERS ? idecontroller[at.interface()] : NULL;
    return c != NULL ? c->device[at.device()] : NULL;
}

static IDEATAPICDROMDevice *scsi_drive(unsigned int id) {
    IDEDevice *dev = scsi_device(id);
    return (dev != NULL && dev->type == IDE_TYPE_CDROM) ? static_cast<IDEATAPICDROMDevice*>(dev) : NULL;
}

static SCSIDiskDevice *scsi_disk(unsigned int id) {
    IDEDevice *dev = scsi_device(id);
    return (dev != NULL && dev->type == IDE_TYPE_HDD) ? static_cast<SCSIDiskDevice*>(dev) : NULL;
}

void IDE_SCSI_CreateBus(Section *settings,SCSIHost *host) {
    IDE_SCSI_DestroyBus();
    for (unsigned int i=0;i < IDE_SCSI_CONTROLLERS;i++)
        idecontroller[MAX_IDE_CONTROLLERS + i] = new IDEController(settings,(unsigned char)(MAX_IDE_CONTROLLERS + i),host,NULL);
}

void IDE_SCSI_DestroyBus(void) {
    for (unsigned int i=0;i < IDE_SCSI_CONTROLLERS;i++) {
        if (idecontroller[MAX_IDE_CONTROLLERS + i] != NULL) {
            delete idecontroller[MAX_IDE_CONTROLLERS + i];
            idecontroller[MAX_IDE_CONTROLLERS + i] = NULL;
        }
    }
    DOS_EnableDriveIDEMenuAll();
}

void IDE_USB_CreatePorts(Section *settings,SCSIHost *host,unsigned int controller,unsigned int ports,unsigned int not_a_drive) {
    IDE_USB_DestroyPorts(controller);
    for (unsigned int i=0;i < ports && i < USB_MAX_PORTS;i++) {
        const unsigned int n = IDE_USB_FIRST + controller * USB_MAX_PORTS + i;
        if (not_a_drive & (1u << i)) continue;
        idecontroller[n] = new IDEController(settings,(unsigned char)n,host,NULL);
    }
}

void IDE_USB_DestroyPorts(unsigned int controller) {
    for (unsigned int i=0;i < USB_MAX_PORTS;i++) {
        const unsigned int n = IDE_USB_FIRST + controller * USB_MAX_PORTS + i;
        if (idecontroller[n] != NULL) {
            delete idecontroller[n];
            idecontroller[n] = NULL;
        }
    }
    DOS_EnableDriveIDEMenuAll();
}

bool IDE_SCSI_IsDisk(unsigned int id) {
    return scsi_disk(id) != NULL;
}

int IDE_SCSI_BIOSDrive(unsigned int id) {
    const IDEATADevice *disk = scsi_disk(id);
    return (disk != NULL && disk->bios_disk_index >= 2 && disk->bios_disk_index < MAX_DISK_IMAGES) ? 0x80 + (int)disk->bios_disk_index - 2 : -1;
}

bool IDE_SCSI_Present(unsigned int id) {
    return scsi_drive(id) != NULL || scsi_disk(id) != NULL;
}

void IDE_SCSI_Command(unsigned int id,const uint8_t in[12]) {
    if (scsi_disk(id) != NULL) { scsi_disk(id)->scsi_command(in); return; }

    IDEATAPICDROMDevice *d = scsi_drive(id);
    if (d == NULL) return;

    /* ATAPI does not have the 6 byte forms of READ and SEEK */
    uint8_t cdb[12];
    memcpy(cdb,in,sizeof(cdb));
    if (in[0] == 0x08 || in[0] == 0x0B) {
        memset(cdb,0,sizeof(cdb));
        cdb[0] = in[0] == 0x08 ? 0x28 : 0x2B;
        cdb[3] = in[1] & 0x1F;
        cdb[4] = in[2];
        cdb[5] = in[3];
        if (in[0] == 0x08) {
            cdb[7] = in[4] == 0 ? 1 : 0;
            cdb[8] = in[4];
        }
    }

    d->command = 0xA0;              /* a packet command, its data move as with DMA: not in blocks of the host's choice */
    d->dma_cmd = true;
    d->atapi_to_host = true;
    d->host_maximum_byte_count = 0xFFFE;
    d->faked_command = false;
    d->sector_i = d->sector_total = 0;
    d->status = IDE_STATUS_BUSY;
    d->state = IDE_DEV_ATAPI_BUSY;
    d->allow_writing = false;
    d->atapi_cmd_i = d->atapi_cmd_total = 12;
    memcpy(d->atapi_cmd,cdb,12);
    d->atapi_cmd_completion();
}

SCSIPhase IDE_SCSI_Phase(unsigned int id,uint8_t *&buffer,size_t &len) {
    IDEATAPICDROMDevice *d = scsi_drive(id);
    SCSIDiskDevice *hd = scsi_disk(id);

    buffer = NULL;
    len = 0;
    if (hd != NULL) {
        if (hd->phase == SCSIPhase::DataIn || hd->phase == SCSIPhase::DataOut) {
            buffer = hd->xfer.data();
            len = hd->xfer.size();
        }
        return hd->phase;
    }
    if (d == NULL) return SCSIPhase::Status;
    if (d->state == IDE_DEV_ATAPI_BUSY) return SCSIPhase::Busy;
    if (d->state != IDE_DEV_DATA_READ && d->state != IDE_DEV_DATA_WRITE) return SCSIPhase::Status;

    buffer = d->sector + d->sector_i;
    len = (size_t)(d->sector_total - d->sector_i);
    if (d->state == IDE_DEV_DATA_READ) return SCSIPhase::DataIn;

    /* IDE moves words, the byte count registers have the length without the padding */
    const size_t exact = ((size_t)(d->lba[2] & 0xFFu) << 8u) | (d->lba[1] & 0xFFu);
    if (len == exact + 1u) len = exact;
    return SCSIPhase::DataOut;
}

void IDE_SCSI_DataDone(unsigned int id) {
    if (scsi_disk(id) != NULL) { scsi_disk(id)->scsi_data_done(); return; }
    IDEATAPICDROMDevice *d = scsi_drive(id);
    if (d == NULL) return;
    d->sector_i = d->sector_total;
    d->io_completion();
}

bool IDE_SCSI_CheckCondition(unsigned int id) {
    if (scsi_disk(id) != NULL) return scsi_disk(id)->check;
    const IDEATAPICDROMDevice *d = scsi_drive(id);
    return d != NULL && (d->status & IDE_STATUS_ERROR) != 0;
}

void IDE_SCSI_SetSense(unsigned int id,uint8_t key,uint8_t asc,uint8_t ascq) {
    if (scsi_disk(id) != NULL) { scsi_disk(id)->set_sense(key,asc,ascq); return; }
    IDEATAPICDROMDevice *d = scsi_drive(id);
    if (d != NULL) d->set_sense(key,asc,ascq);
}

size_t IDE_SCSI_TakeSense(unsigned int id,uint8_t *p,size_t len) {
    SCSIDiskDevice *hd = scsi_disk(id);
    if (hd != NULL) {
        if (len > sizeof(hd->ssense)) len = sizeof(hd->ssense);
        memcpy(p,hd->ssense,len);
        hd->set_sense(0,0,0);
        return len;
    }
    IDEATAPICDROMDevice *d = scsi_drive(id);
    if (d == NULL) return 0;
    if (len > d->sense_length) len = (size_t)d->sense_length;
    memcpy(p,d->sense,len);
    d->set_sense(0);
    return len;
}

void IDE_SCSI_Abort(unsigned int id) {
    if (scsi_disk(id) != NULL) { scsi_disk(id)->scsi_abort(); return; }
    IDEATAPICDROMDevice *d = scsi_drive(id);
    if (d == NULL) return;
    PIC_RemoveSpecificEvents(IDE_DelayedCommand,scsi_drive_pk(id));
    d->abort_normal();
    d->sector_i = d->sector_total = 0;
    d->TransferLengthRemaining = 0;
}

void IDE_SCSI_ResetDrive(unsigned int id) {
    if (scsi_disk(id) != NULL) { scsi_disk(id)->scsi_reset(); return; }
    IDEATAPICDROMDevice *d = scsi_drive(id);
    if (d == NULL) return;
    IDE_SCSI_Abort(id);
    d->set_sense(0);
    d->locked = false;
    d->cur_speed = d->max_speed;
    CDROM_Interface *cdrom = d->getMSCDEXDrive();
    if (cdrom != NULL) cdrom->StopAudio();
}

/* ------------------------------------------------------------------------------------------
 * SATA ports (ahci.h): the drive's side of the link
 * ------------------------------------------------------------------------------------------ */

static IDEDevice *sata_drive(unsigned int port) {
    IDEController *c = port < SATA_MAX_PORTS ? idecontroller[IDE_SATA_FIRST + port] : NULL;
    return c != NULL ? c->device[0] : NULL;
}

void IDE_SATA_CreatePorts(Section *settings,SATAHost *host,unsigned int ports) {
    IDE_SATA_DestroyPorts();
    for (unsigned int i=0;i < ports && i < SATA_MAX_PORTS;i++)
        idecontroller[IDE_SATA_FIRST + i] = new IDEController(settings,(unsigned char)(IDE_SATA_FIRST + i),NULL,host);
}

void IDE_SATA_DestroyPorts(void) {
    for (unsigned int i=0;i < SATA_MAX_PORTS;i++) {
        if (idecontroller[IDE_SATA_FIRST + i] != NULL) {
            delete idecontroller[IDE_SATA_FIRST + i];
            idecontroller[IDE_SATA_FIRST + i] = NULL;
        }
    }
    DOS_EnableDriveIDEMenuAll();
}

bool IDE_SATA_StateLoaded(unsigned int port) {
    const IDEDevice *d = sata_drive(port);
    return d != NULL && d->state_loaded;
}

SATADrive IDE_SATA_Type(unsigned int port) {
    const IDEDevice *d = sata_drive(port);
    if (d == NULL) return SATADrive::None;
    return d->type == IDE_TYPE_CDROM ? SATADrive::Packet : SATADrive::Disk;
}

bool IDE_SATA_IsQueued(unsigned int port,const uint8_t fis[20]) {
    const IDEDevice *d = sata_drive(port);
    if (d == NULL || d->type != IDE_TYPE_HDD || (fis[2] != 0x60 && fis[2] != 0x61)) return false;
    return static_cast<const IDEATADevice*>(d)->f_ncq();
}

void IDE_SATA_Command(unsigned int port,const uint8_t fis[20]) {
    IDEDevice *d = sata_drive(port);
    if (d == NULL) return;

    if (d->state != IDE_DEV_READY) IDE_SATA_Abort(port); /* the host gave up on it */

    uint8_t cmd = fis[2];
    d->feature = fis[3];       d->hob_feature = fis[11];
    d->lba[0] = fis[4];        d->hob_lba[0] = fis[8];
    d->lba[1] = fis[5];        d->hob_lba[1] = fis[9];
    d->lba[2] = fis[6];        d->hob_lba[2] = fis[10];
    d->drivehead = fis[7] & 0xEFu;
    d->count = fis[12];        d->hob_count = fis[13];
    d->faked_command = false;

    if (IDE_SATA_IsQueued(port,fis)) {
        /* a queued command, now that it is its turn, is a DMA command with its sector count in the Features register and
         * force unit access in bit 7 of the Device register */
        d->count = fis[3];
        d->hob_count = fis[11];
        d->feature = d->hob_feature = 0;
        d->drivehead = 0x40;
        cmd = cmd == 0x60 ? 0x25 : ((fis[7] & 0x80u) ? 0x3D : 0x35);
    }

    if (cmd == 0x90) {
        d->execute_device_diagnostic();
        d->raise_irq();
    }
    else d->writecommand(cmd);
}

void IDE_SATA_Packet(unsigned int port,const uint8_t cdb[12]) {
    IDEDevice *d = sata_drive(port);
    if (d == NULL || d->type != IDE_TYPE_CDROM) return;
    for (unsigned int i=0;i < 12 && d->state == IDE_DEV_ATAPI_PACKET_COMMAND;i += 2) d->data_write(host_readw(cdb + i),2);
}

SATAPhase IDE_SATA_Phase(unsigned int port,uint8_t *&buffer,size_t &len) {
    IDEDevice *d = sata_drive(port);

    buffer = NULL;
    len = 0;
    if (d == NULL) return SATAPhase::Idle;
    if (d->state == IDE_DEV_ATAPI_PACKET_COMMAND) return SATAPhase::Packet;
    if (d->state != IDE_DEV_DATA_READ && d->state != IDE_DEV_DATA_WRITE)
        return (d->state == IDE_DEV_READY && !(d->status & IDE_STATUS_BUSY)) ? SATAPhase::Idle : SATAPhase::Busy;

    if (d->type == IDE_TYPE_HDD) {
        IDEATADevice *hd = static_cast<IDEATADevice*>(d);
        buffer = hd->sector + hd->sector_i;
        len = (size_t)(hd->sector_total - hd->sector_i);
    }
    else {
        IDEATAPICDROMDevice *cd = static_cast<IDEATAPICDROMDevice*>(d);
        buffer = cd->sector + cd->sector_i;
        len = (size_t)(cd->sector_total - cd->sector_i);
    }
    return d->state == IDE_DEV_DATA_READ ? SATAPhase::DataIn : SATAPhase::DataOut;
}

void IDE_SATA_DataDone(unsigned int port) {
    IDEDevice *d = sata_drive(port);
    if (d == NULL || (d->state != IDE_DEV_DATA_READ && d->state != IDE_DEV_DATA_WRITE)) return;
    if (d->type == IDE_TYPE_HDD) {
        IDEATADevice *hd = static_cast<IDEATADevice*>(d);
        hd->sector_i = hd->sector_total;
        hd->io_completion();
    }
    else {
        IDEATAPICDROMDevice *cd = static_cast<IDEATAPICDROMDevice*>(d);
        cd->sector_i = cd->sector_total;
        cd->io_completion();
    }
}

void IDE_SATA_Registers(unsigned int port,SATARegisters &r) {
    const IDEDevice *d = sata_drive(port);
    memset(&r,0,sizeof(r));
    if (d == NULL) { r.status = 0x7F; return; }
    r.status = d->status;
    /* the Error register is only written by an error, and by a reset or the diagnostics (01h = passed) */
    r.error = ((d->status & IDE_STATUS_ERROR) || d->command == 0x90 || d->command == 0x08 || d->command == 0) ? (uint8_t)d->feature : 0;
    r.device = d->drivehead;
    r.count = (uint8_t)d->count;
    r.count_exp = d->hob_count;
    for (unsigned int i=0;i < 3;i++) {
        r.lba[i] = (uint8_t)d->lba[i];
        r.lba[i + 3u] = d->hob_lba[i];
    }
    r.dma = d->dma_cmd;
}

void IDE_SATA_QueuedError(unsigned int port,unsigned int tag) {
    IDEDevice *d = sata_drive(port);
    if (d == NULL || d->type != IDE_TYPE_HDD) return;
    SATARegisters r;
    IDE_SATA_Registers(port,r);
    uint8_t *p = static_cast<IDEATADevice*>(d)->ncq_error_log;
    memset(p,0,512);
    p[0] = (uint8_t)tag;
    p[2] = r.status;
    p[3] = r.error;
    memcpy(p + 4,r.lba,3);
    p[7] = r.device;
    memcpy(p + 8,r.lba + 3,3);
    p[12] = r.count;
    p[13] = r.count_exp;
}

double IDE_SATA_TransferTime(unsigned int port,size_t len) {
    const IDEDevice *d = sata_drive(port);
    if (d == NULL) return 0;
    const bool instant = d->type == IDE_TYPE_HDD ? static_cast<const IDEATADevice*>(d)->instant : static_cast<const IDEATAPICDROMDevice*>(d)->instant;
    return instant ? 0 : (double)len / 300000.0; /* 3 Gbps */
}

void IDE_SATA_Abort(unsigned int port) {
    IDEDevice *d = sata_drive(port);
    if (d == NULL) return;
    const unsigned int pk = IDEEventPack(IDE_SATA_FIRST + port,0).get();
    if (d->type == IDE_TYPE_HDD) {
        IDEATADevice *hd = static_cast<IDEATADevice*>(d);
        if (hd->fill_kind != IDEATADevice::FILL_NONE && !hd->fill_background) hd->host_reset_complete(); /* it ends the fill */
        hd->xk = IDEATADevice::XK_NONE;
        hd->sector_i = hd->sector_total = 0;
    }
    else {
        IDEATAPICDROMDevice *cd = static_cast<IDEATAPICDROMDevice*>(d);
        cd->sector_i = cd->sector_total = 0;
        cd->TransferLengthRemaining = 0;
    }
    PIC_RemoveSpecificEvents(IDE_DelayedCommand,pk);
    d->abort_normal();
}

void IDE_SATA_Reset(unsigned int port,bool hard) {
    IDEDevice *d = sata_drive(port);
    if (d == NULL) return;
    IDE_SATA_Abort(port);
    if (d->type == IDE_TYPE_HDD) {
        if (hard) static_cast<IDEATADevice*>(d)->hardware_reset();
        memset(static_cast<IDEATADevice*>(d)->ncq_error_log,0,512);
        static_cast<IDEATADevice*>(d)->ncq_error_log[0] = 0x80;
    }
    d->host_reset_complete();
    d->drivehead = 0;
}

/* ------------------------------------------------------------------------------------------
 * Save states
 *
 * The guest sets up the drives once, at boot: a drive that forgets it (the SET MULTIPLE count, the
 * transfer mode) after a state is loaded in another session takes the guest's writes in the wrong
 * block size and drops data. The state has the registers, the settings, the buffers and the command
 * in progress; the events are in the PIC's state, which is loaded after this. Not in it: what comes
 * from dosbox.conf and the disk image. The contents of the disk image are not in a save state.
 * ------------------------------------------------------------------------------------------ */

/* save state table (pic.cpp) */
void *IDE_DelayedCommand_PIC_Event = (void*)((uintptr_t)IDE_DelayedCommand);
void *IDE_ATA_StandbyTimer_PIC_Event = (void*)((uintptr_t)IDE_ATA_StandbyTimer);
void *IDE_ATA_FillStep_PIC_Event = (void*)((uintptr_t)IDE_ATA_FillStep);
void *IDE_ATAPI_SpinDown_PIC_Event = (void*)((uintptr_t)IDE_ATAPI_SpinDown);
void *IDE_ATAPI_SpinUpComplete_PIC_Event = (void*)((uintptr_t)IDE_ATAPI_SpinUpComplete);
void *IDE_ATAPI_CDInsertion_PIC_Event = (void*)((uintptr_t)IDE_ATAPI_CDInsertion);
void *IDE_BM_TransferDone_PIC_Event = (void*)((uintptr_t)IDE_BM_TransferDone);

namespace {

/* One function describes the state for both directions. Numbers have the same size on every host. */
class IDEStateIO {
public:
    explicit IDEStateIO(std::ostream &s) : o(&s) { }
    explicit IDEStateIO(std::istream &s) : i(&s) { }

    bool loading() const { return i != NULL; }
    bool good() const { return i != NULL ? !i->fail() : !o->fail(); }

    /* saving, or loading and the block does not end here */
    bool more() { return i == NULL || (good() && i->peek() != std::istream::traits_type::eof()); }

    void raw(void *p,size_t len) {
        if (o != NULL) o->write((const char*)p,(std::streamsize)len);
        else i->read((char*)p,(std::streamsize)len);
    }
    /* integers, bool, enum */
    template <class T> void num(T &v) {
        uint8_t b[8] = {};
        host_writeq(b,(uint64_t)v);
        raw(b,8);
        if (loading() && good()) v = (T)host_readq(b);
    }
    void num(double &v) { raw(&v,sizeof(v)); }
    template <class T,class... R> void num(T &v,R&... rest) { num(v); num(rest...); }

    size_t size(size_t n) {
        uint64_t v = n;
        num(v);
        if (!good() || v > 0x4000000u) {
            if (loading()) i->setstate(std::ios::failbit);
            return 0;
        }
        return (size_t)v;
    }
    /* vectors and maps of plain data */
    template <class T> void vec(std::vector<T> &v) {
        const size_t n = size(v.size());
        if (loading()) { v.clear(); v.resize(n); }
        if (n != 0) raw(v.data(),n * sizeof(T));
    }
    template <class K,class V> void map(std::map<K,V> &m) {
        size_t n = size(m.size());
        if (loading()) {
            m.clear();
            while (n-- != 0 && good()) {
                K k = K(); V v = V();
                num(k); item(v);
                m[k] = v;
            }
        }
        else {
            for (auto &e : m) { K k = e.first; num(k); item(e.second); }
        }
    }
private:
    template <class T> void item(T &v) { num(v); }
    template <class T> void item(std::vector<T> &v) { vec(v); }

    std::ostream *o = NULL;
    std::istream *i = NULL;
};

void IDE_StateDevice(IDEStateIO &s,IDEDevice &d) {
    s.num(d.feature,d.count,d.lba[0],d.lba[1],d.lba[2]);
    s.num(d.hob_feature,d.hob_count,d.hob_lba[0],d.hob_lba[1],d.hob_lba[2]);
    s.num(d.command,d.drivehead,d.status,d.state);
    s.num(d.faked_command,d.allow_writing,d.irq_signal,d.dma_cmd,d.motor_on,d.asleep);
}

void IDE_StateATA(IDEStateIO &s,IDEATADevice &d) {
    IDE_StateDevice(s,d);
    /* geometry and capacity as the guest set them (INITIALIZE DEVICE PARAMETERS, SET MAX, DCO) */
    s.num(d.multiple_sector_count,d.heads,d.sects,d.cyls,d.progress_count,d.phys_heads,d.phys_sects,d.phys_cyls);
    s.num(d.LBA,d.native_LBA,d.geo_translate);
    s.num(d.dco_mdma,d.dco_udma,d.dco_w7,d.dco_w21,d.dco_maxlba,d.dco_reduced,d.dco_frozen);
    s.num(d.hpa_nv_max,d.hpa_nv_set,d.hpa_by_ext,d.setmax_state,d.setmax_unlock_count);
    s.raw(d.setmax_pw,sizeof(d.setmax_pw));
    /* command in progress */
    s.raw(d.sector,sizeof(d.sector));
    s.num(d.sector_i,d.sector_total,d.cur_lba,d.cur_count,d.cur_block,d.cmd_ext,d.cmd_lba);
    s.num(d.prev_cmd,d.prev_feature,d.prev_ok,d.last_cmd,d.last_feature,d.cmd_count_in_feature);
    s.num(d.xk,d.xbuf_block,d.fin_err);
    s.vec(d.xbuf);
    s.num(d.xbuf_pos);
    s.num(d.fill_kind,d.fill_lba,d.fill_left,d.fill_done,d.fill_rate,d.fill_background);
    s.raw(d.fill_data,sizeof(d.fill_data));
    s.raw(d.rw_buffer,sizeof(d.rw_buffer));
    /* settings, transfer modes, power management */
    s.num(d.write_cache,d.read_lookahead,d.revert_defaults,d.heads_unloaded,d.ecc_bytes);
    s.num(d.pio_mode,d.mwdma_sel,d.udma_sel,d.rel_irq_en,d.serv_irq_en,d.queue_tag);
    s.num(d.apm_enabled,d.aam_enabled,d.puis_enabled,d.apm_level,d.aam_level);
    s.num(d.wrv_enabled,d.wrv_mode,d.wrv_sectors,d.wrv_done);
    s.num(d.power,d.standby_timer_ms,d.last_activity);
    /* mechanics */
    s.num(d.spin_origin,d.spinning,d.spin_ready_at,d.head_cyl,d.ra_valid,d.ra_first,d.ra_next,d.ra_limit,d.ra_time);
    s.num(d.mech_free_at,d.wb_next,d.poweron_time);
    /* security */
    s.num(d.sec_enabled,d.sec_locked,d.sec_frozen,d.sec_maxlevel,d.sec_erase_prepared,d.sec_master_id,d.sec_attempts);
    s.raw(d.sec_user_pw,sizeof(d.sec_user_pw));
    s.raw(d.sec_master_pw,sizeof(d.sec_master_pw));
    /* SMART, logs, temperature */
    s.num(d.smart_enabled,d.smart_autosave,d.smart_offline_status,d.selftest_status,d.selftest_sub,d.selftest_running);
    s.num(d.selftest_start,d.selftest_end,d.selftest_fail_lba,d.selftest_will_fail,d.offline_end);
    s.raw(d.selective_log,sizeof(d.selective_log));
    s.vec(d.selftest_log);
    s.raw(d.cmd_hist,sizeof(d.cmd_hist));
    s.num(d.cmd_hist_n);
    s.vec(d.error_log);
    s.num(d.error_count,d.spinup_count,d.unload_count,d.poweron_count);
    s.num(d.temp_c,d.temp_t,d.temp_min,d.temp_max,d.temp_life_min,d.temp_life_max,d.temp_interval,d.temp_hist_idx,d.temp_hist_t);
    s.raw(d.temp_hist,sizeof(d.temp_hist));
    s.map(d.host_logs);
    s.map(d.unc_sectors);
    /* streaming */
    s.raw(d.streams,sizeof(d.streams));
    s.vec(d.rd_stream_err);
    s.vec(d.wr_stream_err);
    s.num(d.rd_stream_err_count,d.wr_stream_err_count,d.stream_deadline,d.stream_rc,d.stream_se);
    /* microcode, NV cache, SCT */
    s.vec(d.ucode);
    s.num(d.ucode_next,d.nvc_pm,d.nvc_min_high_s);
    s.map(d.nvc_pinned);
    s.num(d.sct_status,d.sct_action,d.sct_function,d.sct_erc_read,d.sct_erc_write,d.sct_wc_state,d.sct_wc_reorder);
    s.num(d.sct_segment_init,d.sct_xfer,d.sct_lba,d.sct_count,d.sct_pattern,d.sct_ws_background,d.sct_ws_block);
    s.raw(d.sct_ws_data,sizeof(d.sct_ws_data));
}

void IDE_StateSCSIDisk(IDEStateIO &s,SCSIDiskDevice &d) {
    IDE_StateATA(s,d);
    s.raw(d.scdb,sizeof(d.scdb));
    s.num(d.phase,d.next,d.check);
    s.raw(d.ssense,sizeof(d.ssense));
    s.vec(d.xfer);
    s.num(d.xfer_lba,d.xfer_left);
}

void IDE_StateHardDisk(IDEStateIO &s,IDEDevice &d) {
    if (d.controller->scsi != NULL) IDE_StateSCSIDisk(s,static_cast<SCSIDiskDevice&>(d));
    else IDE_StateATA(s,static_cast<IDEATADevice&>(d));
    if (d.controller->sata != NULL) s.raw(static_cast<IDEATADevice&>(d).ncq_error_log,512);
}

void IDE_StateATAPI(IDEStateIO &s,IDEATAPICDROMDevice &d) {
    IDE_StateDevice(s,d);
    /* command in progress */
    s.raw(d.sector,sizeof(d.sector));
    s.num(d.sector_i,d.sector_total,d.atapi_to_host,d.host_maximum_byte_count,d.atapi_cmd_i,d.atapi_cmd_total);
    s.raw(d.atapi_cmd,sizeof(d.atapi_cmd));
    s.num(d.TransferLengthRemaining,d.LBA,d.LBAnext,d.TransferLength,d.TransferSectorType,d.TransferReadCD9,d.TransferSectorSize);
    s.num(d.rcd_type,d.rcd_flags,d.rcd_sub,d.play_start,d.play_len);
    s.raw(d.sense,sizeof(d.sense));
    s.num(d.sense_length);
    s.vec(d.cd_buffer);
    /* settings, disc and tray */
    s.num(d.rmsn_enabled,d.rmsn_mc,d.rmsn_mcr,d.mwdma_sel,d.udma_sel,d.cur_speed);
    s.num(d.tray_open,d.tray_moving,d.locked,d.media_event,d.power_event,d.power_state,d.loading_mode,d.has_changed);
    s.num(d.head_lba,d.rb_valid,d.rb_first,d.rb_next,d.rb_limit,d.rb_time);
    if (s.more()) s.num(d.read_retries,d.no_ecc); /* not in older states */
}

void IDE_StateController(IDEStateIO &s,IDEController &c) {
    s.num(c.select,c.interrupt_enable,c.host_reset,c.hob,c.irq_pending);
}

void IDE_StateBusMaster(IDEStateIO &s,IDEBusMaster &bm) {
    for (unsigned int n=0;n < 2;n++) {
        IDEBusMaster::Channel &c = bm.ch[n];
        s.num(c.cmd,c.st,c.prd,c.prd_cur,c.ent_addr,c.ent_left,c.ent_valid,c.ent_eot,c.exhausted,c.busy,c.used);
        int pending = -1;
        IDEController *ctrl = idecontroller[n];
        for (int d=0;d < 2;d++)
            if (ctrl != NULL && c.pending != NULL && c.pending == ctrl->device[d]) pending = d;
        s.num(pending);
        if (s.loading()) c.pending = (ctrl != NULL && pending >= 0 && pending < 2) ? ctrl->device[pending] : NULL;
    }
    uint8_t config[256] = {};
    if (bm.pci != NULL) memcpy(config,bm.pci->config,sizeof(config));
    s.raw(config,sizeof(config));
    if (s.loading() && s.good() && bm.pci != NULL) {
        memcpy(bm.pci->config,config,sizeof(config));
        bm.base = (uint16_t)(host_readd(config+0x20) & 0xFFF0u);
        bm.io_enabled = (config[0x04] & 0x01) != 0;
        bm.bm_enabled = (config[0x04] & 0x04) != 0;
        bm.install_io();
    }
}

class SerializeIDE : public SaveState::Component {
public:
    SerializeIDE() { SaveState::instance().registerComponent("IDE",*this); }

    bool optional() const override { return true; }

private:
    static const uint32_t version = 1;

    /* what has to be the same to load a block */
    struct Key {
        uint32_t kind = 0;      /* 1 = controller, 2 = hard disk, 3 = CD-ROM, 4 = bus master */
        uint32_t index = 0;     /* controller * 2 + device */
        uint64_t id = 0;        /* I/O base, capacity of the disk image, type of the bus master */
        void io(IDEStateIO &s) { s.num(kind,index,id); }
        bool operator==(const Key &o) const { return kind == o.kind && index == o.index && id == o.id; }
    };

    static void block(std::ostream &stream,Key key,const std::ostringstream &data) {
        IDEStateIO s(stream);
        const std::string b = data.str();
        key.io(s);
        s.size(b.size());
        stream.write(b.data(),(std::streamsize)b.size());
    }

    static Key controllerKey(unsigned int i) {
        Key k; k.kind = 1; k.index = i * 2u; k.id = idecontroller[i]->base_io;
        return k;
    }
    static Key deviceKey(unsigned int i,unsigned int d) {
        Key k; k.index = i * 2u + d;
        const IDEDevice *dev = idecontroller[i]->device[d];
        if (dev->type == IDE_TYPE_HDD) { k.kind = 2; k.id = static_cast<const IDEATADevice*>(dev)->factory_LBA; }
        else if (dev->type == IDE_TYPE_CDROM) k.kind = 3;
        return k;
    }
    static Key busMasterKey(void) {
        Key k; k.kind = 4; k.id = ide_busmaster->piix4 ? 2 : 1;
        return k;
    }

    void getBytes(std::ostream &stream) override {
        IDEStateIO s(stream);
        uint32_t v = version,sel = pc98_ide_select,blocks = 0;
        std::ostringstream all;

        for (unsigned int i=0;i < MAX_DRIVE_CONTROLLERS;i++) {
            IDEController *c = idecontroller[i];
            if (c == NULL) continue;
            { std::ostringstream b; IDEStateIO bs(b); IDE_StateController(bs,*c); block(all,controllerKey(i),b); blocks++; }
            for (unsigned int d=0;d < 2;d++) {
                IDEDevice *dev = c->device[d];
                if (dev == NULL || (dev->type != IDE_TYPE_HDD && dev->type != IDE_TYPE_CDROM)) continue;
                std::ostringstream b; IDEStateIO bs(b);
                if (dev->type == IDE_TYPE_HDD) IDE_StateHardDisk(bs,*dev);
                else IDE_StateATAPI(bs,*static_cast<IDEATAPICDROMDevice*>(dev));
                block(all,deviceKey(i,d),b); blocks++;
            }
        }
        if (ide_busmaster != NULL) {
            std::ostringstream b; IDEStateIO bs(b);
            IDE_StateBusMaster(bs,*ide_busmaster); block(all,busMasterKey(),b); blocks++;
        }

        s.num(v,sel,blocks);
        const std::string b = all.str();
        stream.write(b.data(),(std::streamsize)b.size());
    }

    void setBytes(std::istream &stream) override {
        IDEStateIO s(stream);
        uint32_t v = 0,sel = 0,blocks = 0;

        for (unsigned int i=0;i < MAX_DRIVE_CONTROLLERS;i++)
            for (unsigned int d=0;d < 2;d++)
                if (idecontroller[i] != NULL && idecontroller[i]->device[d] != NULL) idecontroller[i]->device[d]->state_loaded = false;

        s.num(v,sel,blocks);
        if (!s.good() || v != version) {
            LOG_MSG("IDE: save state version %u not supported, IDE state not loaded",(unsigned int)v);
            return;
        }
        if (sel < MAX_IDE_CONTROLLERS) pc98_ide_select = sel;

        for (uint32_t n=0;n < blocks && s.good();n++) {
            Key key;
            key.io(s);
            std::string data(s.size(0),0);
            if (!data.empty()) stream.read(&data[0],(std::streamsize)data.size());
            if (!s.good()) break;

            std::istringstream b(data);
            IDEStateIO bs(b);
            const unsigned int i = key.index / 2u,d = key.index % 2u;
            IDEController *c = i < MAX_DRIVE_CONTROLLERS ? idecontroller[i] : NULL;
            IDEDevice *dev = c != NULL ? c->device[d] : NULL;
            const char *what = "?";
            bool ok = false;

            if (key.kind == 1) {
                what = "controller";
                if (c != NULL && key == controllerKey(i)) { IDE_StateController(bs,*c); ok = true; }
            }
            else if (key.kind == 2 || key.kind == 3) {
                what = key.kind == 2 ? "hard disk" : "CD-ROM drive";
                if (dev != NULL && key == deviceKey(i,d)) {
                    if (key.kind == 2) IDE_StateHardDisk(bs,*dev);
                    else IDE_StateATAPI(bs,*static_cast<IDEATAPICDROMDevice*>(dev));
                    dev->state_loaded = ok = true;
                }
            }
            else if (key.kind == 4) {
                what = "PCI bus master";
                if (ide_busmaster != NULL && key == busMasterKey()) { IDE_StateBusMaster(bs,*ide_busmaster); ok = true; }
            }
            if (!ok) LOG_MSG("IDE: the save state has a %s (%s) that this machine does not have like that, its state is not loaded",
                what,i < MAX_IDE_CONTROLLERS ? ideslot[i] : (i < IDE_SATA_FIRST ? "SCSI bus" : (i < IDE_USB_FIRST ? "SATA port" : "USB port")));
            else if (!bs.good()) LOG_MSG("IDE: the save state of the %s is damaged",what);
        }
        if (!s.good()) LOG_MSG("IDE: the save state is damaged, IDE state not complete");
    }
} dummy_ide;

}

/* the events in the loaded PIC state are for the devices of the state */
void IDE_RestoreEvents(void) {
    for (unsigned int i=0;i < MAX_DRIVE_CONTROLLERS;i++) {
        for (unsigned int d=0;d < 2;d++) {
            const IDEDevice *dev = idecontroller[i] != NULL ? idecontroller[i]->device[d] : NULL;
            if (dev != NULL && dev->state_loaded) continue;
            const unsigned int pk = IDEEventPack(i,d).get();
            PIC_RemoveSpecificEvents(IDE_DelayedCommand,pk);
            PIC_RemoveSpecificEvents(IDE_ATA_StandbyTimer,pk);
            PIC_RemoveSpecificEvents(IDE_ATA_FillStep,pk);
            PIC_RemoveSpecificEvents(IDE_ATAPI_SpinDown,pk);
            PIC_RemoveSpecificEvents(IDE_ATAPI_SpinUpComplete,pk);
            PIC_RemoveSpecificEvents(IDE_ATAPI_CDInsertion,pk);
        }
    }
    AHCI_StateLoaded();
}
