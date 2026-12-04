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

#ifndef DOSBOX_IMAGE_DISK_NFD_H
#define DOSBOX_IMAGE_DISK_NFD_H

#include "bios_disk.h"

class imageDiskNFD : public imageDisk {
public:
	Int13Status Read_Sector(uint32_t head,uint32_t cylinder,uint32_t sector,void * data,unsigned int req_sector_size=0) override;
	Int13Status Write_Sector(uint32_t head,uint32_t cylinder,uint32_t sector,const void * data,unsigned int req_sector_size=0) override;
	Int13Status Read_AbsoluteSector(uint32_t sectnum, void * data) override;
	Int13Status Write_AbsoluteSector(uint32_t sectnum, const void * data) override;
	bool Get_Track(uint32_t cylinder,uint32_t head,std::vector<imageDiskTrackSector> &sectors) override;
	Int13Status Read_Track_Sector(uint32_t cylinder,uint32_t head,unsigned int index,void *data,unsigned int size) override;
	Int13Status Write_Track_Sector(uint32_t cylinder,uint32_t head,unsigned int index,const void *data,unsigned int size) override;

	imageDiskNFD(FILE *imgFile, const char *imgName, uint32_t imgSizeK, bool isHardDisk, unsigned int revision);
	virtual ~imageDiskNFD();

    struct vfdentry {
        uint8_t         track = 0,head = 0,sector = 0;
        uint16_t        sector_size = 0;

        uint32_t        data_offset = 0;
        uint32_t        entry_offset = 0; // offset of the 12-byte entry this came from (if nonzero)

        uint16_t        trackindex = 0;   // physical track (cylinder * 2 + head) the sector is on
        uint8_t         n = 0;            // ID field N (size code)
        bool            fm = false;       // single density (flMFM = 0)
        bool            deleted = false;  // deleted data address mark (flDDAM)
        uint8_t         status = 0;       // PC-98 disk BIOS result when the image was made (byStatus)

        vfdentry() {}

        uint16_t getSectorSize(void) const {
            return sector_size;
        }
    };

    vfdentry *findSector(uint8_t head,uint8_t track,uint8_t sector/*TODO: physical head?*/,unsigned int req_sector_size=0);
    const vfdentry *trackSector(uint32_t cylinder,uint32_t head,unsigned int index) const;

    std::vector<vfdentry> dents;
};

#endif
