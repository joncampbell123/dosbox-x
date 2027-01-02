/*
 *  Copyright (C) 2026  The DOSBox-X Team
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

#include <array>
#include <cstdint>

#include "dosbox.h"

#include "bios.h"
#include "bios_disk.h"
#include "callback.h"
#include "cpu.h"
#include "dos/drives.h"
#include "floppy.h"
#include "ide.h"
#include "int13.h"
#include "mem.h"
#include "paging.h"
#include "regs.h"

extern bool int13_disk_change_detect_enable;
extern bool int13_extensions_enable;
extern bool int13_enable_48bitLBA;
extern PhysPt floppyparm0;

static Bitu call_int13 = 0;
static Int13Status last_status;
static uint8_t last_drive;
static bool killRead;

static uint8_t GetDosDriveNumber(uint8_t biosNum) {
    switch(biosNum) {
        case 0x0:
            return 0x0;
        case 0x1:
            return 0x1;
        case 0x80:
            return 0x2;
        case 0x81:
            return 0x3;
        case 0x82:
            return 0x4;
        case 0x83:
            return 0x5;
        default:
            return 0x7f;
    }
}

static bool driveInactive(uint8_t driveNum) {
    if(driveNum>=MAX_DISK_IMAGES) {
        LOG(LOG_BIOS,LOG_DEBUG)("INT 13h: BIOS drive 0x%02x does not exist", reg_dl);
        last_status = Int13Status::BadCommand;
        CALLBACK_SCF(true);
        return true;
    }
    if(imageDiskList[driveNum] == NULL) {
        LOG(LOG_BIOS,LOG_DEBUG)("INT 13h: BIOS drive 0x%02x is not active", reg_dl);
        last_status = Int13Status::BadCommand;
        CALLBACK_SCF(true);
        return true;
    }
    if(!imageDiskList[driveNum]->active) {
        LOG(LOG_BIOS,LOG_DEBUG)("INT 13h: BIOS drive 0x%02x is not active", reg_dl);
        last_status = Int13Status::BadCommand;
        CALLBACK_SCF(true);
        return true;
    }
    return false;
}

struct DiskAddressPacket
{
    uint8_t  size = 0;
    uint8_t  reserved = 0;
    uint16_t sector_count = 0;
    uint16_t buffer_offset = 0;
    uint16_t buffer_segment = 0;
    uint32_t sector = 0;
};

static bool ReadDiskAddressPacket(uint16_t segment, uint16_t offset, DiskAddressPacket &packet)
{
    packet.size = real_readb(segment, offset++);
    packet.reserved = real_readb(segment, offset++);
    packet.sector_count = real_readw(segment, offset); offset += 2;
    packet.buffer_offset = real_readw(segment, offset); offset += 2;
    packet.buffer_segment = real_readw(segment, offset); offset += 2;
    packet.sector = real_readd(segment, offset); offset += 4;

    // The 0x18-byte form uses a flat buffer pointer, which INT 13h does not
    // currently support. Do not silently use its legacy segment:offset fields.
    if (packet.size != 0x10 || packet.reserved != 0) {
        LOG(LOG_BIOS,LOG_WARN)("INT 13h: Invalid disk address packet size %u or reserved byte %u",
                               packet.size,
                               packet.reserved);
        return false;
    }

    /* Although sector addressing is 64-bit, the 32-bit 2 TB limit is sufficient. */
    if (real_readd(segment, offset)) {
        LOG(LOG_BIOS,LOG_WARN)("INT 13h: 64-bit sector addressing is not supported");
        return false;
    }

    return true;
}

void IDE_ResetDiskByBIOS(unsigned char disk);
void IDE_EmuINT13DiskReadByBIOS(unsigned char disk,unsigned int cyl,unsigned int head,unsigned sect,bool to_buffer,uint16_t buf_seg,uint16_t buf_off);
bool IDE_GetPhysGeometry(unsigned char disk,uint32_t &heads,uint32_t &cyl,uint32_t &sect,uint32_t &size, uint64_t &LBA);
void IDE_EmuINT13DiskReadByBIOS_LBA(unsigned char disk,uint64_t lba,bool to_buffer,uint16_t buf_seg,uint16_t buf_off);

void diskio_delay(Bits value/*bytes*/, int type = -1);

/* For El Torito "No emulation" INT 13 services */
unsigned char INT13_ElTorito_NoEmuDriveNumber = 0;
CDROM_Interface * INT13_ElTorito_cdrom = NULL;
signed char INT13_ElTorito_IDEInterface = -1; /* (controller * 2) + (is_slave?1:0) */
char INT13_ElTorito_NoEmuCDROMDrive = 0;

bool GetMSCDEXDrive(unsigned char drive_letter, CDROM_Interface **_cdrom);

/* Bytes/sector for a floppy transfer as a real BIOS would use it: taken from the disk
 * base table pointed to by INT 1Eh (offset +3, sector-size code 0=128,1=256,2=512,3=1024,...)
 * rather than assuming 512. A guest may reprogram INT 1Eh to access non-512 media. */
static uint32_t floppyDPT_sector_size(void) {
    RealPt dpt = RealGetVec(0x1E);
    if (dpt) {
        uint8_t code = real_readb(RealSeg(dpt), RealOff(dpt) + 3);
        if (code <= 6) return 128u << code;
    }
    return 512;
}

constexpr auto int13_max_sector_size = 128u << 6u;
constexpr auto int13_edd_sector_size = 512u;
constexpr auto int13_cdrom_sector_size = 2048u;

/* A floppy image on drive 0/1 is accessed through the floppy drive emulation, which accounts for
 * the motor, seek and rotation time of a real drive the same way for INT 13h and the FDC. */
static bool INT13_IsFloppyDrive(uint8_t drivenum) {
    return drivenum < 2 && imageDiskList[drivenum] != NULL &&
           imageDiskList[drivenum]->class_id != imageDisk::ID_EL_TORITO_FLOPPY;
}

static void INT13_FloppyAccessLBA(uint8_t drivenum, uint32_t lba, unsigned int transferred, bool failed, FloppyInt13Op op) {
    uint32_t heads, cyls, sects, size;
    imageDiskList[drivenum]->Get_Geometry(&heads, &cyls, &sects, &size);
    if (heads == 0 || sects == 0) return;
    FLOPPY_INT13_Access(drivenum, lba / (heads * sects), (lba / sects) % heads, (lba % sects) + 1, transferred, failed, op);
}

/* A hard disk attached to IDE emulation is accessed through the IDE drive emulation, which accounts for
 * spin up (after the OS put the drive in standby), seek, rotation, read-ahead and write cache the same way
 * for INT 13h as for direct IDE access. Other hard disks wait for the "hard drive data rate limit". */
static bool INT13_IsIDEHardDisk(uint8_t drivenum) {
    return drivenum >= 2 && drivenum < MAX_DISK_IMAGES && imageDiskList[drivenum] != NULL &&
           IDE_BIOS_DiskAttached(drivenum);
}

static void INT13_IDEAccessCHS(uint8_t drivenum, uint32_t cylinder, uint32_t head, uint32_t sector, unsigned int count, IDEBiosDiskOp op) {
    const imageDisk *disk = imageDiskList[drivenum];
    const uint64_t lba = ((uint64_t)cylinder * disk->heads + head) * disk->sectors + (sector != 0 ? sector - 1u : 0u);
    IDE_BIOS_DiskAccess(drivenum, lba, count, op);
}

static void INT13_SetTransferredSectorCount(uint16_t dap_segment,
                                             uint16_t dap_offset,
                                             uint16_t sector_count)
{
    // RBIL specifies that failed EDD reads report the completed block count here.
    real_writew(dap_segment, dap_offset + 2, sector_count);
}

static Bitu INT13_ReadElToritoSectors(const DiskAddressPacket &packet,
                                      uint16_t dap_segment,
                                      uint16_t dap_offset)
{
    if (!INT13_ElTorito_cdrom) {
        last_status = Int13Status::BadCommand;
        reg_ah = 0x01;
        CALLBACK_SCF(true);
        return CBRET_NONE;
    }

    auto *const cdrom = INT13_ElTorito_cdrom;
    std::array<uint8_t, int13_cdrom_sector_size> sector_buffer = {};
    auto buffer_offset = packet.buffer_offset;
    const bool instant = IDE_CDROMInstantMode(INT13_ElTorito_NoEmuCDROMDrive);

    for (uint32_t sector_index = 0; sector_index < packet.sector_count; ++sector_index) {
        if (!instant) diskio_delay(int13_edd_sector_size);
        if (killRead || !cdrom->ReadSectorsHost(sector_buffer.data(),
                                                false,
                                                packet.sector + sector_index,
                                                1)) {
            INT13_SetTransferredSectorCount(dap_segment,
                                            dap_offset,
                                            static_cast<uint16_t>(sector_index));
            killRead = false;
            last_status = Int13Status::SectorNotFound;
            LOG(LOG_BIOS,LOG_DEBUG)("INT 13h: El Torito read failed at LBA %u", packet.sector + sector_index);
            reg_ah = static_cast<uint8_t>(last_status);
            CALLBACK_SCF(true);
            cdrom->Release();
            return CBRET_NONE;
        }

        if (buffer_offset <= 0x10000u - int13_cdrom_sector_size) {
            MEM_BlockWrite(PhysMake(packet.buffer_segment, buffer_offset), sector_buffer.data(), sector_buffer.size());
            buffer_offset = static_cast<uint16_t>(buffer_offset + int13_cdrom_sector_size);
        }
        else {	/* the offset goes on at 0 in the middle of the sector */
            for (const auto byte : sector_buffer)
                real_writeb(packet.buffer_segment, buffer_offset++, byte);
        }
    }

    last_status = Int13Status::NoError;
    reg_ah = 0x00;
    CALLBACK_SCF(false);
    return CBRET_NONE;
}

static Bitu INT13_ExtendedReadSectors(uint8_t drivenum, bool any_images)
{
    const auto dap_segment = SegValue(ds);
    const auto dap_offset = reg_si;
    DiskAddressPacket packet = {};
    if (!ReadDiskAddressPacket(dap_segment, dap_offset, packet) ||
        packet.sector_count == 0) {
        last_status = Int13Status::BadCommand;
        reg_ah = 0x01;
        CALLBACK_SCF(true);
        return CBRET_NONE;
    }

    if (INT13_ElTorito_NoEmuDriveNumber != 0 &&
        INT13_ElTorito_NoEmuDriveNumber == reg_dl)
        return INT13_ReadElToritoSectors(packet, dap_segment, dap_offset);

    if (!any_images) {
        // Inherit the Earth cdrom uses this as a disk test.
        if ((reg_dl & 0x80) && reg_dh == 0 && (reg_cl & 0x3f) == 1) {
            last_status = Int13Status::NoError;
            reg_ah = 0;
            CALLBACK_SCF(false);
            return CBRET_NONE;
        }
    }

    if (driveInactive(drivenum)) {
        reg_ah = 0xff;
        CALLBACK_SCF(true);
        return CBRET_NONE;
    }

    auto *const disk = imageDiskList[drivenum];
    std::array<uint8_t, int13_max_sector_size> sector_buffer = {};
    if (disk->getSectSize() > sector_buffer.size()) {
        LOG(LOG_BIOS,LOG_WARN)("INT 13h: Extended read failed because drive 0x%02x has %u-byte sectors",
                               reg_dl,
                               disk->getSectSize());
        last_status = Int13Status::Timeout;
        reg_ah = static_cast<uint8_t>(last_status);
        CALLBACK_SCF(true);
        return CBRET_NONE;
    }

    const bool ide_timed = INT13_IsIDEHardDisk(drivenum);
    if (ide_timed) IDE_BIOS_DiskAccess(drivenum, packet.sector, packet.sector_count, IDEBiosDiskOp::Read);

    auto buffer_offset = packet.buffer_offset;
    for (uint32_t sector_index = 0; sector_index < packet.sector_count; ++sector_index) {
        sector_buffer.fill(0);
        last_status = disk->Read_AbsoluteSector(packet.sector + sector_index,
                                                sector_buffer.data());

        if (drivenum < 2) {
            if (!INT13_IsFloppyDrive(drivenum)) diskio_delay(int13_edd_sector_size, 0); // Floppy
        }
        else if (!ide_timed) diskio_delay(int13_edd_sector_size);

        const auto data_transferred = last_status == Int13Status::NoError ||
                                      last_status == Int13Status::DataError;

        /* the fake I/O may read the data port into the buffer (REP INSW), when the sector data
         * is written over it below */
        IDE_EmuINT13DiskReadByBIOS_LBA(reg_dl, packet.sector + sector_index,
                                       !killRead && data_transferred,
                                       packet.buffer_segment, static_cast<uint16_t>(buffer_offset));

        if (!killRead && data_transferred) {
            for (auto byte = sector_buffer.cbegin();
                 byte != sector_buffer.cbegin() + int13_edd_sector_size;
                 ++byte)
                real_writeb(packet.buffer_segment, buffer_offset++, *byte);
        }

        if (last_status != Int13Status::NoError || killRead) {
            INT13_SetTransferredSectorCount(
                dap_segment,
                dap_offset,
                static_cast<uint16_t>(sector_index + (data_transferred && !killRead))
            );
            if (INT13_IsFloppyDrive(drivenum))
                INT13_FloppyAccessLBA(drivenum, packet.sector, sector_index, true, FloppyInt13Op::Read);
            killRead = false;
            if (last_status == Int13Status::NoError) last_status = Int13Status::SectorNotFound;
            LOG(LOG_BIOS,LOG_DEBUG)("INT 13h: Extended read failed on drive 0x%02x at LBA %u (status 0x%02x)",
                                    reg_dl,
                                    packet.sector + sector_index,
                                    static_cast<uint8_t>(last_status));
            reg_ah = static_cast<uint8_t>(last_status);
            CALLBACK_SCF(true);
            return CBRET_NONE;
        }
    }

    if (INT13_IsFloppyDrive(drivenum))
        INT13_FloppyAccessLBA(drivenum, packet.sector, packet.sector_count, false, FloppyInt13Op::Read);

    last_status = Int13Status::NoError;
    reg_ah = 0x00;
    CALLBACK_SCF(false);
    return CBRET_NONE;
}

static Bitu INT13_ReadSectors(uint8_t drivenum)
{
    if (reg_al == 0) {
        last_status = Int13Status::BadCommand;
        reg_ah = 0x01;
        CALLBACK_SCF(true);
        return CBRET_NONE;
    }

    if (drivenum >= MAX_DISK_IMAGES || imageDiskList[drivenum] == NULL) {
        if (drivenum >= DOS_DRIVES || !Drives[drivenum] || Drives[drivenum]->isRemovable()) {
            last_status = Int13Status::BadCommand;
            reg_ah = 0x01;
            CALLBACK_SCF(true);
            return CBRET_NONE;
        }

        // Inherit the Earth cdrom and Amberstar use this as a disk test.
        if ((reg_dl & 0x80) && reg_dh == 0 && (reg_cl & 0x3f) == 1) {
            if (reg_ch == 0) {
                // Write MBR data for the Amberstar installer.
                real_writeb(SegValue(es), reg_bx + 0x1be, 0x80);
                real_writeb(SegValue(es), reg_bx + 0x1c2, 0x06);
            }
            last_status = Int13Status::NoError;
            reg_ah = 0;
            CALLBACK_SCF(false);
            return CBRET_NONE;
        }
    }

    if (driveInactive(drivenum)) {
        reg_ah = 0xff;
        CALLBACK_SCF(true);
        return CBRET_NONE;
    }

    auto *const disk = imageDiskList[drivenum];
    std::array<uint8_t, int13_max_sector_size> sector_buffer = {};
    if (disk->getSectSize() > sector_buffer.size()) {
        LOG(LOG_BIOS,LOG_WARN)("INT 13h: Read failed because drive 0x%02x has %u-byte sectors",
                               reg_dl,
                               disk->getSectSize());
        imageDiskChange[drivenum] = false;
        last_status = Int13Status::Timeout;
        reg_ah = 0x80; /* timeout */
        CALLBACK_SCF(true);
        return CBRET_NONE;
    }

    /* If the disk changed, the first INT 13h read signals an error and sets AH = 06h. */
    if (drivenum < 2 && imageDiskChange[drivenum]) {
        LOG(LOG_BIOS,LOG_DEBUG)("INT 13h: Failing first read of drive 0x%02x to indicate a disk change", reg_dl);
        imageDiskChange[drivenum] = false;
        last_status = Int13Status::DiskChanged;
        reg_ah = 0x06;
        CALLBACK_SCF(true);
        return CBRET_NONE;
    }

    const auto is_hard_drive = (reg_dl & 0x80) != 0;
    const auto cylinder = is_hard_drive ? static_cast<uint32_t>(reg_ch | ((reg_cl & 0xc0) << 2))
                                        : static_cast<uint32_t>(reg_ch);
    const auto first_sector = is_hard_drive ? static_cast<uint32_t>(reg_cl & 0x3f)
                                            : static_cast<uint32_t>(reg_cl);
    const auto transfer_size = is_hard_drive ? 512u : floppyDPT_sector_size();
    const auto buffer_segment = SegValue(es);
    auto buffer_offset = reg_bx;

    const bool ide_timed = INT13_IsIDEHardDisk(drivenum);
    if (ide_timed) INT13_IDEAccessCHS(drivenum, cylinder, reg_dh, first_sector, reg_al, IDEBiosDiskOp::Read);

    for (Bitu sector_index = 0; sector_index < reg_al; ++sector_index) {
        // A DPT sector may be smaller or larger than the mounted image sector.
        // Zeroing first ensures that larger guest transfers are padded.
        sector_buffer.fill(0);
        last_status = disk->Read_Sector(
            static_cast<uint32_t>(reg_dh),
            cylinder,
            first_sector + sector_index,
            sector_buffer.data()
        );

        if (disk->class_id == imageDisk::ID_EL_TORITO_FLOPPY) diskio_delay(512);
        else if (drivenum >= 2 && !ide_timed) diskio_delay(512);

        /* Real controllers transfer data for CRC-error sectors. */
        const bool data_transferred = !killRead && (last_status == Int13Status::NoError ||
                                                    last_status == Int13Status::DataError);

        /* IDE emulation: simulate the state change after a real BIOS INT 13h read. The fake
         * I/O may read the data port into the buffer (REP INSW), when the sector data is written
         * over it below. */
        IDE_EmuINT13DiskReadByBIOS(
            reg_dl,
            cylinder,
            static_cast<uint32_t>(reg_dh),
            first_sector + sector_index,
            data_transferred && transfer_size == 512u,
            buffer_segment,
            static_cast<uint16_t>(buffer_offset)
        );

        if (data_transferred) {
            for (uint32_t byte_index = 0; byte_index < transfer_size; ++byte_index)
                real_writeb(buffer_segment, buffer_offset++, sector_buffer[byte_index]);
        }

        if (last_status != Int13Status::NoError || killRead) {
            if (INT13_IsFloppyDrive(drivenum))
                FLOPPY_INT13_Access(drivenum, cylinder, reg_dh, first_sector, static_cast<unsigned int>(sector_index), true, FloppyInt13Op::Read);
            killRead = false;
            if (last_status == Int13Status::NoError) last_status = Int13Status::SectorNotFound;
            LOG(LOG_BIOS,LOG_DEBUG)("INT 13h: Read failed on drive 0x%02x at C/H/S %u/%u/%u (status 0x%02x)",
                                    reg_dl,
                                    cylinder,
                                    static_cast<uint32_t>(reg_dh),
                                    static_cast<uint32_t>(first_sector + sector_index),
                                    static_cast<uint8_t>(last_status));
            reg_ah = static_cast<uint8_t>(last_status);
            CALLBACK_SCF(true);
            return CBRET_NONE;
        }
    }

    if (INT13_IsFloppyDrive(drivenum))
        FLOPPY_INT13_Access(drivenum, cylinder, reg_dh, first_sector, reg_al, false, FloppyInt13Op::Read);

    last_status = Int13Status::NoError;
    reg_ah = 0x00;
    CALLBACK_SCF(false);
    return CBRET_NONE;
}

static Bitu INT13_DiskService(void) {
    uint16_t segat, bufptr;
    uint8_t sectbuf[2048/*CD-ROM support*/];
    uint8_t  drivenum;
    Bitu  i,t;
    uint32_t rd_cyl = 0, rd_sect = 0, secsz = 512;
    uint64_t LBA = 0;
    last_drive = reg_dl;
    drivenum = GetDosDriveNumber(reg_dl);
    bool any_images = false;
    for (const auto *const image : imageDiskList) {
        if (image) {
            any_images = true;
            break;
        }
    }

    // unconditionally enable the interrupt flag
    CALLBACK_SIF(true);

    /* map out functions 0x40-0x48 if not emulating INT 13h extensions */
    if (!int13_extensions_enable && reg_ah >= 0x40 && reg_ah <= 0x48) {
        LOG(LOG_BIOS,LOG_WARN)("INT 13h: Guest requested disabled extensions (AH=0x%02x); set 'int 13 extensions=1' to enable them",
                               reg_ah);
        reg_ah=0xff;
        CALLBACK_SCF(true);
        return CBRET_NONE;
    }

    // NOTE: the 0xff error code returned in some cases is questionable; 0x01 seems more correct
    switch(reg_ah) {
    case 0x0: /* Reset disk */
        {
            /* if there aren't any diskimages (so only localdrives and virtual drives)
             * always succeed on reset disk. If there are diskimages then and only then
             * do real checks
             */
            if (any_images && driveInactive(drivenum)) {
                /* driveInactive sets carry flag if the specified drive is not available */
                if ((machine==MCH_CGA) || (machine==MCH_AMSTRAD) || (machine==MCH_PCJR) || (machine==MCH_OLIVETTI) || (machine==MCH_3270PC)) {
                    /* those bioses call floppy drive reset for invalid drive values */
                    if (((imageDiskList[0]) && (imageDiskList[0]->active)) || ((imageDiskList[1]) && (imageDiskList[1]->active))) {
                        if (machine!=MCH_PCJR && reg_dl<0x80) reg_ip++;
                        last_status = Int13Status::NoError;
                        CALLBACK_SCF(false);
                    }
                }
                return CBRET_NONE;
            }
            if (machine!=MCH_PCJR && reg_dl<0x80) reg_ip++;
            if (reg_dl >= 0x80) {
                IDE_ResetDiskByBIOS(reg_dl);
                /* the BIOS resets the drive, sets its parameters and recalibrates it */
                if (INT13_IsIDEHardDisk(drivenum)) IDE_BIOS_DiskAccess(drivenum, 0, 0, IDEBiosDiskOp::Recalibrate);
            }
            else FLOPPY_INT13_Reset();
            last_status = Int13Status::NoError;
            CALLBACK_SCF(false);
        }
        break;
    case 0x1: /* Get status of last operation */

        if(last_status != Int13Status::NoError) {
            reg_ah = (uint8_t)last_status;
            CALLBACK_SCF(true);
        } else {
            reg_ah = 0x00;
            CALLBACK_SCF(false);
        }
        break;
    case 0x2: /* Read sectors */
        return INT13_ReadSectors(drivenum);
    case 0x3: /* Write sectors */
        
        if(driveInactive(drivenum) || !imageDiskList[drivenum]) {
            reg_ah = 0xff;
            CALLBACK_SCF(true);
            return CBRET_NONE;
        }

        /* INT 13h is limited to 512 bytes/sector (as far as I know).
         * The sector buffer in this function is limited to 512 bytes/sector,
         * so this is also a protection against overrunning the stack if you
         * mount a PC-98 disk image (1024 bytes/sector) and try to read it with INT 13h. */
        if (imageDiskList[drivenum]->sector_size > sizeof(sectbuf)) {
            LOG(LOG_BIOS,LOG_WARN)("INT 13h: Write failed because drive 0x%02x has %u-byte sectors",
                                   reg_dl,
                                   imageDiskList[drivenum]->sector_size);

            imageDiskChange[drivenum] = false;

            reg_ah = 0x80; /* timeout */
            CALLBACK_SCF(true);
            return CBRET_NONE;
        }

        /* See INT 13h AH=02h read: floppies use 8-bit cylinder/8-bit sector, hard disks 10-bit/6-bit. */
        rd_cyl  = (reg_dl & 0x80) ? (uint32_t)(reg_ch | ((reg_cl & 0xc0) << 2)) : (uint32_t)reg_ch;
        rd_sect = (reg_dl & 0x80) ? (uint32_t)(reg_cl & 63) : (uint32_t)reg_cl;
        bufptr = reg_bx;
        /* Floppies transfer the bytes/sector given by the INT 1Eh disk base table; hard disks use the image sector size. */
        secsz = (reg_dl & 0x80) ? imageDiskList[drivenum]->getSectSize() : floppyDPT_sector_size();
        if (secsz > sizeof(sectbuf)) {
            LOG(LOG_BIOS,LOG_WARN)("INT 13h: DPT bytes/sector %u exceeds buffer, clamping to %u",
                                   static_cast<unsigned int>(secsz),
                                   static_cast<unsigned int>(sizeof(sectbuf)));
            secsz = sizeof(sectbuf);
        }
        if (INT13_IsIDEHardDisk(drivenum))
            INT13_IDEAccessCHS(drivenum, rd_cyl, reg_dh, rd_sect, reg_al, IDEBiosDiskOp::Write);
        for(i=0;i<reg_al;i++) {
            for(t=0;t<secsz;t++) {
                sectbuf[t] = real_readb(SegValue(es),bufptr);
                bufptr++;
            }

            if(drivenum < 2) {
                if (!INT13_IsFloppyDrive(drivenum)) diskio_delay(512, 0); // Floppy
            }
            else if (!INT13_IsIDEHardDisk(drivenum))
                diskio_delay(512);

            last_status = imageDiskList[drivenum]->Write_Sector((uint32_t)reg_dh, rd_cyl, rd_sect + i, &sectbuf[0]);
            if(last_status != Int13Status::NoError) {
                if (INT13_IsFloppyDrive(drivenum))
                    FLOPPY_INT13_Access(drivenum, rd_cyl, reg_dh, rd_sect, static_cast<unsigned int>(i), true, FloppyInt13Op::Write);
                reg_ah = (uint8_t)last_status;
                CALLBACK_SCF(true);
                return CBRET_NONE;
            }
        }
        if (INT13_IsFloppyDrive(drivenum))
            FLOPPY_INT13_Access(drivenum, rd_cyl, reg_dh, rd_sect, reg_al, false, FloppyInt13Op::Write);
        reg_ah = 0x00;
        CALLBACK_SCF(false);
        break;
    case 0x04: /* Verify sectors */
        if (reg_al==0) {
            reg_ah = 0x01;
            CALLBACK_SCF(true);
            return CBRET_NONE;
        }
        if(driveInactive(drivenum)) {
            reg_ah = (uint8_t)last_status;
            return CBRET_NONE;
        }

        /* TODO: Finish coding this section */
        /*
        segat = SegValue(es);
        bufptr = reg_bx;
        for(i=0;i<reg_al;i++) {
            last_status = imageDiskList[drivenum]->Read_Sector((uint32_t)reg_dh, rd_cyl, rd_sect+i, sectbuf);
            if(last_status != 0x00) {
                LOG(LOG_BIOS,LOG_DEBUG)("INT 13h: Verify failed on drive 0x%02x", reg_dl);
                CALLBACK_SCF(true);
                return CBRET_NONE;
            }
            for(t=0;t<512;t++) {
                real_writeb(segat,bufptr,sectbuf[t]);
                bufptr++;
            }
        }*/
        if (INT13_IsFloppyDrive(drivenum))
            FLOPPY_INT13_Access(drivenum, reg_ch, reg_dh, reg_cl, reg_al, false, FloppyInt13Op::Verify);
        else if ((reg_dl & 0x80) && INT13_IsIDEHardDisk(drivenum))
            INT13_IDEAccessCHS(drivenum, (uint32_t)(reg_ch | ((reg_cl & 0xc0) << 2)), reg_dh, (uint32_t)(reg_cl & 63), reg_al, IDEBiosDiskOp::Verify);
        reg_ah = 0x00;
        //Qbix: The following codes don't match my specs. al should be number of sector verified
        //reg_al = 0x10; /* CRC verify failed */
        //reg_al = 0x00; /* CRC verify succeeded */
        CALLBACK_SCF(false);
          
        break;
    case 0x05: /* Format track */
        /* ignore it. I just fucking want FORMAT.COM to write the FAT structure for God's sake */
        LOG(LOG_BIOS,LOG_WARN)("INT 13h: Format track is ignored");
        if (driveInactive(drivenum)) {
            reg_ah = 0xff;
            CALLBACK_SCF(true);
            return CBRET_NONE;
        }
        if (INT13_IsFloppyDrive(drivenum))
            FLOPPY_INT13_Access(drivenum, reg_ch, reg_dh, 1, 0, false, FloppyInt13Op::Format);
        CALLBACK_SCF(false);
        reg_ah = 0x00;
        break;
    case 0x06: /* Format track set bad sector flags */
        /* ignore it. I just fucking want FORMAT.COM to write the FAT structure for God's sake */
        LOG(LOG_BIOS,LOG_WARN)("INT 13h: Format track bad-sector flags are ignored (AH=06h)");
        if (driveInactive(drivenum)) {
            reg_ah = 0xff;
            CALLBACK_SCF(true);
            return CBRET_NONE;
        }
        CALLBACK_SCF(false);
        reg_ah = 0x00;
        break;
    case 0x07: /* Format track set bad sector flags */
        /* ignore it. I just fucking want FORMAT.COM to write the FAT structure for God's sake */
        LOG(LOG_BIOS,LOG_WARN)("INT 13h: Format track bad-sector flags are ignored (AH=07h)");
        if (driveInactive(drivenum)) {
            reg_ah = 0xff;
            CALLBACK_SCF(true);
            return CBRET_NONE;
        }
        CALLBACK_SCF(false);
        reg_ah = 0x00;
        break;
    case 0x08: /* Get drive parameters */
        if(driveInactive(drivenum)) {
            if(drivenum == 0) {
                // if no floppy drive 0 mounted, return fixed values for 1.44MB drive
                // This fixes a problem in some DOS applications that occurred when booting from the hard disk without a mounted floppy disk.
                reg_ax = 0x00;
                reg_bl = 4;
                reg_ch = 79;
                reg_cl = 18;
                reg_dh = 1;
                reg_dl = 1;
                last_status = Int13Status::NoError;
                CALLBACK_SCF(false);
                {/*fill in ES:DI*/
                    /* Even though BIOSes document vectors pointed at tables,
                     * return the address in BIOS because Windows 95 apparently
                     * likes to replace INT 0x1E with a pointer to whatever else
                     * it decides, and then complain that the floppy controller
                     * isn't working without ever touching I/O ports. What a jackass. */
                    reg_di = floppyparm0 & 0xFu;
                    CPU_SetSegGeneral(es,floppyparm0 >> 4u);
                }
                return CBRET_NONE;
            }
            last_status = Int13Status::DriveParamFailed;
            reg_ah = (uint8_t)last_status;
            CALLBACK_SCF(true);
            return CBRET_NONE;
        }
        reg_ax = 0x00;
        reg_bl = imageDiskList[drivenum]->GetBiosType();
        uint32_t tmpheads, tmpcyl, tmpsect, tmpsize;
        imageDiskList[drivenum]->Get_Geometry(&tmpheads, &tmpcyl, &tmpsect, &tmpsize);
        if (tmpcyl==0) LOG(LOG_BIOS,LOG_ERROR)("INT 13h: Drive 0x%02x has zero cylinders", reg_dl);
        else tmpcyl--;      // cylinder count -> max cylinder
        if (tmpheads==0) LOG(LOG_BIOS,LOG_ERROR)("INT 13h: Drive 0x%02x has zero heads", reg_dl);
        else tmpheads--;    // head count -> max head

        /* older BIOSes were known to subtract 1 or 2 additional "reserved" cylinders.
         * some code, such as Windows 3.1 WDCTRL, might assume that fact. emulate that here */
        {
            uint32_t reserv = imageDiskList[drivenum]->Get_Reserved_Cylinders();
            if (tmpcyl > reserv) tmpcyl -= reserv;
            else tmpcyl = 0;
        }

        reg_ch = (uint8_t)(tmpcyl & 0xff);
        if (reg_dl & 0x80) /* hard disk: 10-bit cylinder, 6-bit sector */
            reg_cl = (uint8_t)(((tmpcyl >> 2) & 0xc0) | (tmpsect & 0x3f));
        else /* floppy: 8-bit cylinder in CH, 8-bit sector in CL */
            reg_cl = (uint8_t)(tmpsect & 0xff);
        reg_dh = (uint8_t)tmpheads;
        last_status = Int13Status::NoError;
        if (reg_dl&0x80) {  // harddisks
            /* do NOT fill in ES:DI for hard disks, it causes Windows 95 to crash at startup! */
            reg_dl = 0;
            for (int index = 2; index < MAX_DISK_IMAGES; index++) {
                if (imageDiskList[index] != NULL) reg_dl++;
            }
        } else {        // floppy disks
            {/*fill in ES:DI*/
                /* Even though BIOSes document vectors pointed at tables,
                 * return the address in BIOS because Windows 95 apparently
                 * likes to replace INT 0x1E with a pointer to whatever else
                 * it decides, and then complain that the floppy controller
                 * isn't working without ever touching I/O ports. What a jackass. */
                if (reg_dl < 2) {
                    reg_di = (floppyparm0 & 0xFu) + (reg_dl * 11u);
                    CPU_SetSegGeneral(es,floppyparm0 >> 4u);
                }
                else {
                    reg_di = 0;
                    CPU_SetSegGeneral(es,0);
                }
            }
            reg_dl = 0;
            if(imageDiskList[0] != NULL) reg_dl++;
            if(imageDiskList[1] != NULL) reg_dl++;
        }
        CALLBACK_SCF(false);
        break;
    case 0x0C: /* Seek to cylinder (hard disk) */
        if (!(reg_dl & 0x80) || driveInactive(drivenum)) {
            if (!(reg_dl & 0x80)) {
                reg_ah = 0x01;
                CALLBACK_SCF(true);
            }
            return CBRET_NONE;
        }
        if (INT13_IsIDEHardDisk(drivenum))
            INT13_IDEAccessCHS(drivenum, (uint32_t)(reg_ch | ((reg_cl & 0xc0) << 2)), reg_dh, 1, 1, IDEBiosDiskOp::Seek);
        last_status = Int13Status::NoError;
        reg_ah = 0x00;
        CALLBACK_SCF(false);
        break;
    case 0x11: /* Recalibrate drive */
        if ((reg_dl & 0x80) && drivenum < MAX_DISK_IMAGES && INT13_IsIDEHardDisk(drivenum))
            IDE_BIOS_DiskAccess(drivenum, 0, 0, IDEBiosDiskOp::Recalibrate);
        reg_ah = 0x00;
        CALLBACK_SCF(false);
        break;
    case 0x15: /* Get disk type */
        /* Korean Powerdolls uses this to detect harddrives */
        LOG(LOG_BIOS,LOG_DEBUG)("INT 13h: Get disk type requested for drive 0x%02x", reg_dl);
        if (any_images) {
            if(driveInactive(drivenum)) {
                last_status = Int13Status::DriveParamFailed;
                reg_ah = (uint8_t)last_status;
                CALLBACK_SCF(true);
                return CBRET_NONE;
            }
            imageDiskList[drivenum]->Get_Geometry(&tmpheads, &tmpcyl, &tmpsect, &tmpsize);
            uint64_t largesize = tmpheads*tmpcyl*tmpsect*tmpsize;
            largesize/=512;
            uint32_t ts = static_cast<uint32_t>(largesize);
            /* 01h = floppy drive without change line, 02h = with change line, 03h = hard disk. With 2 for a
             * floppy MS-DOS starts calling INT 13h AH=16h. On the PC/AT the 40-track double density
             * (360K) drives have no change line, the 1.2M, 720K, 1.44M and 2.88M drives do. Windows 1.01
             * SETUP takes a drive with a change line for a 1.2M drive and formats a 360K disk as 1.2M. */
            if (drivenum < 2)
                reg_ah = (int13_disk_change_detect_enable && imageDiskList[drivenum]->GetBiosType() >= 2) ? 2 : 1;
            else
                reg_ah = 3;
            if(reg_ah == 3) {
                reg_cx = static_cast<uint16_t>(ts >>16);
                reg_dx = static_cast<uint16_t>(ts & 0xffff);
            }
            CALLBACK_SCF(false);
        } else {
            if (drivenum <DOS_DRIVES && (Drives[drivenum] || drivenum <2)) {
                if (drivenum <2) {
                    //TODO use actual size (using 1.44 for now).
                    reg_ah = (int13_disk_change_detect_enable?2:1); // type
//                  reg_cx = 0;
//                  reg_dx = 2880; //Only set size for harddrives.
                } else {
                    //TODO use actual size (using 105 mb for now).
                    reg_ah = 0x3; // type
                    reg_cx = 3;
                    reg_dx = 0x4800;
                }
                CALLBACK_SCF(false);
            } else { 
                LOG(LOG_BIOS,LOG_DEBUG)("INT 13h: Get disk type requested for unavailable drive 0x%02x", reg_dl);
                reg_ah=0xff;
                CALLBACK_SCF(true);
            }
        }
        break;
    case 0x16: /* Detect disk change (apparently added to XT BIOSes in 1986 according to RBIL) */
	if (int13_disk_change_detect_enable) {
		LOG(LOG_BIOS,LOG_DEBUG)("INT 13h: Detect disk change requested for drive 0x%02x", reg_dl);
		if(driveInactive(drivenum)) {
			last_status = Int13Status::Timeout;
			reg_ah = (uint8_t)last_status;
			CALLBACK_SCF(true);
		}
		else if (drivenum < 2) {
			if (imageDiskChange[drivenum]) {
				imageDiskChange[drivenum] = false;
				last_status = Int13Status::DiskChanged; // change line active
				reg_ah = (uint8_t)last_status;
				CALLBACK_SCF(true);
			}
			else {
				last_status = Int13Status::NoError; // no change
				reg_ah = (uint8_t)last_status;
				CALLBACK_SCF(false);
			}
		}
		else {
			last_status = Int13Status::DiskChanged; // not supported (because it's a hard drive)
			reg_ah = (uint8_t)last_status;
			CALLBACK_SCF(true);
		}
	}
	else {
		reg_ah=0xff; // not supported
		CALLBACK_SCF(true);
	}
	break;
    case 0x17: /* Set disk type for format */
        /* Pirates! needs this to load */
        killRead = true;
        reg_ah = 0x00;
        CALLBACK_SCF(false);
        break;
    case 0x41: /* Check Extensions Present */
        if ((reg_bx == 0x55aa) && !(driveInactive(drivenum))) {
            LOG(LOG_BIOS,LOG_DEBUG)("INT 13h: Extensions requested for drive 0x%02x", reg_dl);
            reg_ah=0x1; /* 1.x extension supported */
            reg_bx=0xaa55;  /* Extensions installed */
            reg_cx=0x1; /* Extended disk access functions (AH=42h-44h,47h,48h) supported */
            CALLBACK_SCF(false);
            break;
        }
        LOG(LOG_BIOS,LOG_DEBUG)("INT 13h: Extensions are unavailable for drive 0x%02x (BX=0x%04x)", reg_dl, reg_bx);
        CALLBACK_SCF(true);
        break;
    case 0x42: /* Extended Read Sectors From Drive */
        return INT13_ExtendedReadSectors(drivenum, any_images);
    case 0x43: { /* Extended Write Sectors to Drive */
        if(driveInactive(drivenum)) {
            reg_ah = 0xff;
            CALLBACK_SCF(true);
            return CBRET_NONE;
        }

        DiskAddressPacket packet = {};
        if (!ReadDiskAddressPacket(SegValue(ds), reg_si, packet) ||
            packet.sector_count == 0) {
            reg_ah = 0x01;
            CALLBACK_SCF(true);
            return CBRET_NONE;
        }

        if (INT13_IsIDEHardDisk(drivenum))
            IDE_BIOS_DiskAccess(drivenum, packet.sector, packet.sector_count, IDEBiosDiskOp::Write);
        bufptr = packet.buffer_offset;
        for(i=0;i<packet.sector_count;i++) {
            for(t=0;t<imageDiskList[drivenum]->getSectSize();t++) {
                sectbuf[t] = real_readb(packet.buffer_segment,bufptr);
                bufptr++;
            }

            if(drivenum < 2) {
                if (!INT13_IsFloppyDrive(drivenum)) diskio_delay(512, 0); // Floppy
            }
            else if (!INT13_IsIDEHardDisk(drivenum))
                diskio_delay(512);

            last_status = imageDiskList[drivenum]->Write_AbsoluteSector(packet.sector+i, &sectbuf[0]);
            if(last_status != Int13Status::NoError) {
                if (INT13_IsFloppyDrive(drivenum))
                    INT13_FloppyAccessLBA(drivenum, packet.sector, static_cast<unsigned int>(i), true, FloppyInt13Op::Write);
                reg_ah = (uint8_t)last_status;
                CALLBACK_SCF(true);
                return CBRET_NONE;
            }
        }
        if (INT13_IsFloppyDrive(drivenum))
            INT13_FloppyAccessLBA(drivenum, packet.sector, packet.sector_count, false, FloppyInt13Op::Write);
        reg_ah = 0x00;
        CALLBACK_SCF(false);
        break;
    }
    case 0x44: /* Extended Verify Sectors [http://www.ctyme.com/intr/rb-0711.htm] */
        if(driveInactive(drivenum)) {
            reg_ah = 0xff;
            CALLBACK_SCF(true);
            return CBRET_NONE;
        }
        /* Just signal success, we don't actually verify anything, but the drive takes the time */
        if (INT13_IsIDEHardDisk(drivenum)) {
            DiskAddressPacket packet = {};
            if (ReadDiskAddressPacket(SegValue(ds), reg_si, packet) && packet.sector_count != 0)
                IDE_BIOS_DiskAccess(drivenum, packet.sector, packet.sector_count, IDEBiosDiskOp::Verify);
        }
        reg_ah = 0x00;
        CALLBACK_SCF(false);
        break;
    case 0x47: { /* Extended Seek */
        if(driveInactive(drivenum)) {
            reg_ah = 0xff;
            CALLBACK_SCF(true);
            return CBRET_NONE;
        }
        DiskAddressPacket packet = {};
        if (!ReadDiskAddressPacket(SegValue(ds), reg_si, packet)) {
            reg_ah = 0x01;
            CALLBACK_SCF(true);
            return CBRET_NONE;
        }
        if (INT13_IsIDEHardDisk(drivenum))
            IDE_BIOS_DiskAccess(drivenum, packet.sector, 1, IDEBiosDiskOp::Seek);
        last_status = Int13Status::NoError;
        reg_ah = 0x00;
        CALLBACK_SCF(false);
        break;
    }
    case 0x48: { /* get drive parameters */
        uint16_t bufsz;

        if(driveInactive(drivenum)) {
            reg_ah = 0xff;
            CALLBACK_SCF(true);
            return CBRET_NONE;
        }

        segat = SegValue(ds);
        bufptr = reg_si;
        bufsz = real_readw(segat,bufptr+0);
        if (bufsz < 0x1A) {
            reg_ah = 0xff;
            CALLBACK_SCF(true);
            return CBRET_NONE;
        }
        if (bufsz > 0x1E) bufsz = 0x1E;
        else bufsz = 0x1A;

        tmpheads = tmpcyl = tmpsect = tmpsize = 0;
        if(!IDE_GetPhysGeometry(drivenum, tmpheads, tmpcyl, tmpsect, tmpsize, LBA)) {
            imageDiskList[drivenum]->Get_Geometry(&tmpheads, &tmpcyl, &tmpsect, &tmpsize);
            LBA = imageDiskList[drivenum]->getLBA();
        }
        real_writew(segat,bufptr+0x00,bufsz);
        real_writew(segat,bufptr+0x02,0x0003);  /* C/H/S valid, DMA boundary errors handled */
        real_writed(segat,bufptr+0x04,tmpcyl);
        real_writed(segat,bufptr+0x08,tmpheads);
        real_writed(segat,bufptr+0x0C,tmpsect);
        real_writed(segat,bufptr+0x10, int13_enable_48bitLBA?(uint32_t)(LBA & 0xFFFFFFFF): (uint32_t)(LBA > 0x0FFFFFFF?0x0FFFFFFF:LBA)); /* LBA lower 32bit */
        real_writed(segat,bufptr+0x14, int13_enable_48bitLBA?(uint32_t)(LBA >> 32):0); /* LBA upper 32bit */
        real_writew(segat,bufptr+0x18,512);
        if (bufsz >= 0x1E)
            real_writed(segat,bufptr+0x1A,0xFFFFFFFF); /* no EDD information available */

        reg_ah = 0x00;
        CALLBACK_SCF(false);
        } break;
    case 0x4B: /* Terminate disk emulation or get emulation status */
        /* NTS: Windows XP CD-ROM boot requires this call to work or else setup cannot find its own files. */
        if (reg_dl == 0x7F || (INT13_ElTorito_NoEmuDriveNumber != 0 && INT13_ElTorito_NoEmuDriveNumber == reg_dl)) {
            if (reg_al <= 1) {
                PhysPt p = (SegValue(ds) << 4) + reg_si;
                phys_writeb(p + 0x00,0x13);
                phys_writeb(p + 0x01,(0/*no emulation*/) + ((INT13_ElTorito_IDEInterface >= 0) ? 0x40 : 0));
                phys_writeb(p + 0x02,INT13_ElTorito_NoEmuDriveNumber);
                if (INT13_ElTorito_IDEInterface >= 0) {
                        phys_writeb(p + 0x03,(unsigned char)(INT13_ElTorito_IDEInterface >> 1)); /* which IDE controller */
                        phys_writew(p + 0x08,INT13_ElTorito_IDEInterface & 1);/* bit 0: IDE master/slave */
                }
                else {
                        phys_writeb(p + 0x03,0);
                        phys_writew(p + 0x08,0);
                }
                phys_writed(p + 0x04,0);
                phys_writew(p + 0x0A,0);
                phys_writew(p + 0x0C,0);
                phys_writew(p + 0x0E,0);
                phys_writeb(p + 0x10,0);
                phys_writeb(p + 0x11,0);
                phys_writeb(p + 0x12,0);
                reg_ah = 0x00;
                CALLBACK_SCF(false);
                break;
            }
            else {
                reg_ah=0xff;
                CALLBACK_SCF(true);
                return CBRET_NONE;
            }
        }
        else {
            reg_ah=0xff;
            CALLBACK_SCF(true);
            return CBRET_NONE;
        }
        break;
    default:
        LOG(LOG_BIOS,LOG_WARN)("INT 13h: Unsupported function AH=0x%02x requested for drive 0x%02x", reg_ah, reg_dl);
        reg_ah=0xff;
        CALLBACK_SCF(true);
    }
    return CBRET_NONE;
}

/* The motor-on port write of a floppy access from virtual 8086 mode, as guest code.
 *
 * To find out which BIOS drive is which drive of the floppy controller, the 32-bit floppy driver of
 * Windows 95/98/ME (HSFLOP.PDR) traps the digital output register of the controller and calls INT 13h
 * to WRITE a sector. A BIOS turns the motor on first, so the driver sees the drive and motor bits, and
 * then returns from the INT 13h itself: the BIOS never gets to run on and nothing is written. Without
 * the port write the driver does not find the drive, and the write overwrites the boot sector of the
 * disk with whatever the buffer has in it.
 *
 * Because the BIOS call may end in the middle this cannot be a nested call into the guest
 * (CPU_ForceV86FakeIO_Out). INT 13h goes on in this code instead, which has a callback of its own for
 * the disk access after the port write. */
static Bitu call_int13_floppy = 0;

static bool INT13_FloppyPortWriteV86(void) {
    uint16_t port;
    uint8_t value;

    if (!(cpu.pmode && GETFLAG(VM))) return false;
    if (reg_ah < 0x02 || reg_ah > 0x05 || !INT13_IsFloppyDrive(reg_dl)) return false;
    if (!FLOPPY_INT13_FakeV86IO(reg_dl, port, value)) return false;

    if (call_int13_floppy == 0) {
        /* the highest free callback: the other callbacks keep their numbers (save states) */
        call_int13_floppy = CALLBACK_AllocateLast();
        CALLBACK_Setup(call_int13_floppy, &INT13_DiskService, CB_IRET, "Int 13 floppy access from virtual 8086 mode");
    }

    const uint8_t before[] = {
        0x50,                                                   /* PUSH AX */
        0x52,                                                   /* PUSH DX */
        0xBA, (uint8_t)(port & 0xFF), (uint8_t)(port >> 8),     /* MOV DX,port */
        0xB0, value,                                            /* MOV AL,value */
        0xEE,                                                   /* OUT DX,AL */
        0x5A,                                                   /* POP DX */
        0x58                                                    /* POP AX */
    };
    const PhysPt p = CALLBACK_PhysPointer(call_int13_floppy);
    PhysPt w = p;
    for (const uint8_t b : before) phys_writeb(w++, b);
    w += (PhysPt)CALLBACK_WriteInstr(w, call_int13_floppy);
    phys_writeb(w++, 0xCF);                                     /* IRET */
    MEM_CodeWritten(p, w - p);

    const RealPt entry = CALLBACK_RealPointer(call_int13_floppy);
    SegSet16(cs, RealSeg(entry));
    reg_ip = RealOff(entry);
    return true;
}

static Bitu INT13_DiskHandler(void) {
    if (INT13_FloppyPortWriteV86()) return CBRET_NONE;
    return INT13_DiskService();
}

void CALLBACK_DeAllocate(Bitu in);

Bitu BIOS_GetINT13Callback()
{
    return call_int13;
}

void BIOS_UnsetupINT13()
{
    if (call_int13 != 0) {
        CALLBACK_DeAllocate(call_int13);
        RealSetVec(0x13,0); /* zero INT 13h for now */
        call_int13 = 0;
    }
    if (call_int13_floppy != 0) {
        CALLBACK_DeAllocate(call_int13_floppy);
        call_int13_floppy = 0;
    }
}

void BIOS_SetupINT13()
{
    call_int13 = CALLBACK_Allocate();
    CALLBACK_Setup(call_int13, &INT13_DiskHandler, CB_INT13, "Int 13 Bios disk");
    RealSetVec(0x13, CALLBACK_RealPointer(call_int13));
    killRead = false;
}
