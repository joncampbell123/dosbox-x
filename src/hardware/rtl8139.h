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


/* RTL8139 PCI network card (rtl8139.cpp), used by ne2000.cpp for [ne2000] card type=rtl8139 */

#ifndef DOSBOX_RTL8139_H
#define DOSBOX_RTL8139_H

#include <stdint.h>

enum : uint32_t { /* where the BIOS puts it: the I/O base if nicbase does not say another one, the memory base always */
	RTL8139_DEFAULT_IO = 0xDC00,
	RTL8139_MEMBASE = 0xF0120000
};

/* mac: the address that goes in the EEPROM of the card */
bool RTL8139_Create(uint32_t iobase,uint32_t membase,unsigned int irq,const unsigned char *mac);
void RTL8139_Destroy(void);
void RTL8139_Reset(uint32_t iobase,uint32_t membase);
bool RTL8139_Running(void);			/* the guest uses it */
void RTL8139_UpdateLink(bool up);
unsigned int RTL8139_GetIOBase(void);		/* 0 if it is not mapped */
void RTL8139_ReceiveFrame(const unsigned char *buf,unsigned int len);

/* ne2000.cpp: send a frame of the card to the network */
void NE2K_TransmitFrame(const unsigned char *buf,unsigned int len);

#endif
