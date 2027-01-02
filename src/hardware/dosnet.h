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

/* What the network drivers of the DOSBox-X DOS kernel have in common (dosnet.cpp): the helpers of the NE2000
 * emulation, which they send and receive with, and the interrupt of the card. */

#ifndef DOSBOX_DOSNET_H
#define DOSBOX_DOSNET_H

#include "mem.h"

/* ne2000.cpp */
bool NE2K_IsInit(void);
bool NE2K_GetHardwareAddress(unsigned char *buf);
unsigned int NE2K_GetIRQ(void);
unsigned int NE2K_GetIOBase(void);
uint32_t NE2K_GetSpeed(void);
bool NE2K_SendPacket(const unsigned char *buf,unsigned int len);

const unsigned int DOSNET_MIN_FRAME = 60;
const unsigned int DOSNET_MAX_FRAME = 1514;

/* A driver that calls the programs that use it from the interrupt of the card */
class DOSNET_IRQClient {
public:
	virtual ~DOSNET_IRQClient() {}

	/* Set the registers and the address of the next routine to call, and push the parameters that the routine removes.
	 * False if there is nothing to do. The interrupt flag is the one that the routine gets, it is clear if nothing is
	 * done about it. If it is set, this can be called again before the routine has returned. */
	virtual bool IRQCall(RealPt &routine) = 0;
	/* The routine has returned */
	virtual void IRQReturn(void) = 0;
};

/* The interrupt vector of the card is taken while there is a client */
void DOSNET_HookIRQ(DOSNET_IRQClient *client);
void DOSNET_UnhookIRQ(DOSNET_IRQClient *client);
void DOSNET_RaiseIRQ(void);

/* Milliseconds: as good as now. A driver that waits until a time has to allow for this, because the sums are not exact:
 * an event that finds itself 1e-13 ms early and waits for the rest would run again and again, while the time stands still. */
const double DOSNET_TIME_ERROR = 0.0001;

/* Milliseconds that a card needs to send a frame */
double DOSNET_FrameTime(unsigned int len);

#endif
