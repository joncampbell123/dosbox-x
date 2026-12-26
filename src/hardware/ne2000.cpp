#include "config.h"

#include "dosbox.h"
#include <string.h>
#include <list>
#include <string>
#include <stdio.h>
#include "logging.h"
#include "support.h"
#include "inout.h"
#include "setup.h"
#include "callback.h"
#include "timer.h"
#include "pic.h"
#include "cpu.h"
#include "setup.h"
#include "control.h"
#include "hardware.h"

#ifdef WIN32
# include <winsock.h>
#endif

/* Couldn't find a real spec for the NE2000 out there, hence this is adapted heavily from Bochs */


/////////////////////////////////////////////////////////////////////////
// $Id: ne2k.cc,v 1.56.2.1 2004/02/02 22:37:22 cbothamy Exp $
/////////////////////////////////////////////////////////////////////////
//
//  Copyright (C) 2002  MandrakeSoft S.A.
//
//    MandrakeSoft S.A.
//    43, rue d'Aboukir
//    75002 Paris - France
//    http://www.linux-mandrake.com/
//    http://www.mandrakesoft.com/
//
//  This library is free software; you can redistribute it and/or
//  modify it under the terms of the GNU Lesser General Public
//  License as published by the Free Software Foundation; either
//  version 2 of the License, or (at your option) any later version.
//
//  This library is distributed in the hope that it will be useful,
//  but WITHOUT ANY WARRANTY; without even the implied warranty of
//  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
//  Lesser General Public License for more details.
//
//  You should have received a copy of the GNU General Public License along
//  with this program; if not, write to the Free Software Foundation, Inc.,
//  51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA.

// Peter Grehan (grehan@iprg.nokia.com) coded all of this
// NE2000/ether stuff.

#include "ne2000.h"
#include "bios.h"
#include "pci_bus.h"

Bits RegisterPCIDevice(PCI_Device* device, Bits bus, Bits slot);

#if !defined(OSFREE)
# if C_IPX
#  include "ipx.h"
# endif
#endif

#include "ethernet.h"
bool NE2K_GetMacAddress(unsigned char *buf);
uint32_t NE2K_GetSpeed(void);
EthernetConnection* ethernet = nullptr;

bool ne2k_ipx_redirect = false;
unsigned int ne2k_ipx_highest_variant = 0; // Windows 95 likes to try all three variations as it runs

#if !defined(OSFREE)
# if C_IPX
void ethernetSendToIPX(const unsigned char *outptr, unsigned int outlen, unsigned int vari);
void IPX_IncomingEthernet(const unsigned char *destmac,const unsigned char *buf,unsigned int len);
bool IPX_WantsEthernet(void);
static bool NE2K_IPXPeerPacket(const unsigned char *frame,const unsigned char *ipx,unsigned int ipxlen,unsigned int vari);

bool is_IPX_ethernet_frame(const unsigned char *buf,unsigned int len,const unsigned char **outbuf,unsigned int *outlen,unsigned int *vari) {
	if (outbuf && outlen) {
		*outbuf = NULL;
		*outlen = 0;
		*vari = 0;
	}

	if (len >= 32) {
		/* bytes 0-5: destination Ethernet MAC
		 * bytes 6-11: source Ethernet MAC
		 * bytes 12-13: EtherType (or length if less than 1536) */
		const unsigned int EtherType = be16toh( *((uint16_t*)(buf+12)) );

		/* NTS: I noticed Windows 95 likes to try all three forms of IPX packet */

		if (EtherType == 0x8137) {
			if (outbuf && outlen) {
				*outbuf = buf+14;
				*outlen = len-14;
				*vari = IPX_8137;
			}

			return true;
		}

		if (EtherType < 1536) {
			/* <16-bit len> 0xFFFF
			 *
			 * or
			 *
			 * <16-bit len> 0xE0E003 0xFFFF    (LLC header between len and packet) */
			if (*((uint16_t*)(buf+14)) == 0xFFFF) {
				if (outbuf && outlen) {
					*outbuf = buf+14;
					*outlen = len-14;
					*vari = IPX_OLD;
				}

				return true;
			}

			if (memcmp(buf+14,"\xE0\xE0\x03\xFF\xFF",5) == 0) {
				if (outbuf && outlen) {
					*outbuf = buf+17;
					*outlen = len-17;
					*vari = IPX_OLD_LLC;
				}

				return true;
			}
		}
	}

	return false;
}
# endif
#endif

static void NE2000_TX_Event(Bitu val);
static bool NE2K_LinkUp(void);
#if !defined(OSFREE)
bool DOSNET_IsActive(void);
void DOSNET_Receive(const unsigned char *buf,unsigned int len);
#endif
void VFILE_Remove(const char *name,const char *dir = "");
void Capture_WritePacket(bool send,const unsigned char *buf,size_t len);

//Never completely fill the ne2k ring so that we never
// hit the unclear completely full buffer condition.
#define BX_NE2K_NEVER_FULL_RING (1)

#define LOG_THIS theNE2kDevice->
//#define BX_DEBUG 
//#define BX_INFO 
#define BX_NULL_TIMER_HANDLE 0
//#define BX_PANIC 
//#define BX_ERROR 
#define BX_RESET_HARDWARE 0
#define BX_RESET_SOFTWARE 1

bool addne2k = false;
static char bxtmp[1024];

static inline void BX_INFO(const char *msg,...) {
    va_list va;

    va_start(va,msg);
    vsnprintf(bxtmp,sizeof(bxtmp)-1,msg,va);
    va_end(va);

    LOG(LOG_MISC,LOG_NORMAL)("BX_INFO: %s",bxtmp);
}

static inline void BX_DEBUG(const char *msg,...) {
    if (false/*TOO MUCH DEBUG INFO*/) {
        va_list va;

        va_start(va,msg);
        vsnprintf(bxtmp,sizeof(bxtmp)-1,msg,va);
        va_end(va);

        LOG(LOG_MISC,LOG_DEBUG)("BX_DEBUG: %s",bxtmp);
    }
}

static inline void BX_ERROR(const char *msg,...) {
    va_list va;

    va_start(va,msg);
    vsnprintf(bxtmp,sizeof(bxtmp)-1,msg,va);
    va_end(va);

    LOG_MSG("BX_ERROR: %s",bxtmp);
}

static inline void BX_PANIC(const char *msg,...) {
    va_list va;

    va_start(va,msg);
    vsnprintf(bxtmp,sizeof(bxtmp)-1,msg,va);
    va_end(va);

    LOG_MSG("BX_PANIC: %s",bxtmp);
    E_Exit("BX_PANIC condition");
}

bx_ne2k_c* theNE2kDevice = NULL;

  
bx_ne2k_c::bx_ne2k_c(void)
{
  s.tx_timer_index = BX_NULL_TIMER_HANDLE;
}


bx_ne2k_c::~bx_ne2k_c(void)
{
  // nothing for now
}

// Realtek data sheets: "The STA bit controls nothing. It only reflects the value written to this bit."
// The RTL8029 driver of Windows 98 writes the command register with both bits clear, to select a page.
bool bx_ne2k_c::running(void) const {
  return !s.CR.stop && (s.CR.start || s.rtl8019as);
}

void bx_ne2k_c::raise_irq(void) {
  if (s.base_irq > 0 && s.active) PIC_SetIRQLine((unsigned int)s.base_irq,PIC_LINE_NE2000,true);
}

void bx_ne2k_c::lower_irq(void) {
  if (s.base_irq > 0) PIC_SetIRQLine((unsigned int)s.base_irq,PIC_LINE_NE2000,false);
}

//
// reset - restore state to power-up, cancelling all i/o
//
void
bx_ne2k_c::reset(unsigned type)
{
    (void)type;//UNUSED
  BX_DEBUG ("reset");
  // Zero out registers and memory
  memset( & BX_NE2K_THIS s.CR,  0, sizeof(BX_NE2K_THIS s.CR) );
  memset( & BX_NE2K_THIS s.ISR, 0, sizeof(BX_NE2K_THIS s.ISR));
  memset( & BX_NE2K_THIS s.IMR, 0, sizeof(BX_NE2K_THIS s.IMR));
  memset( & BX_NE2K_THIS s.DCR, 0, sizeof(BX_NE2K_THIS s.DCR));
  memset( & BX_NE2K_THIS s.TCR, 0, sizeof(BX_NE2K_THIS s.TCR));
  memset( & BX_NE2K_THIS s.TSR, 0, sizeof(BX_NE2K_THIS s.TSR));
  //memset( & BX_NE2K_THIS s.RCR, 0, sizeof(BX_NE2K_THIS s.RCR));
  memset( & BX_NE2K_THIS s.RSR, 0, sizeof(BX_NE2K_THIS s.RSR));
  BX_NE2K_THIS s.tx_timer_active = 0;
  BX_NE2K_THIS s.local_dma  = 0;
  BX_NE2K_THIS s.page_start = 0;
  BX_NE2K_THIS s.page_stop  = 0;
  BX_NE2K_THIS s.bound_ptr  = 0;
  BX_NE2K_THIS s.tx_page_start = 0;
  BX_NE2K_THIS s.num_coll   = 0;
  BX_NE2K_THIS s.tx_bytes   = 0;
  BX_NE2K_THIS s.fifo       = 0;
  BX_NE2K_THIS s.remote_dma = 0;
  BX_NE2K_THIS s.remote_start = 0;
  BX_NE2K_THIS s.remote_bytes = 0;
  BX_NE2K_THIS s.tallycnt_0 = 0;
  BX_NE2K_THIS s.tallycnt_1 = 0;
  BX_NE2K_THIS s.tallycnt_2 = 0;

  //memset( & BX_NE2K_THIS s.physaddr, 0, sizeof(BX_NE2K_THIS s.physaddr));
  //memset( & BX_NE2K_THIS s.mchash, 0, sizeof(BX_NE2K_THIS s.mchash));
  BX_NE2K_THIS s.curr_page = 0;

  BX_NE2K_THIS s.rempkt_ptr   = 0;
  BX_NE2K_THIS s.localpkt_ptr = 0;
  BX_NE2K_THIS s.address_cnt  = 0;

  memset( & BX_NE2K_THIS s.mem, 0, sizeof(BX_NE2K_THIS s.mem));
  
  BX_NE2K_THIS s.tx_nolink = false;

  // Set power-up conditions
  BX_NE2K_THIS s.CR.stop      = 1;
    BX_NE2K_THIS s.CR.rdma_cmd  = 4;
  BX_NE2K_THIS s.ISR.reset    = 1;
  BX_NE2K_THIS s.DCR.longaddr = 1;
  lower_irq();
  //DEV_pic_lower_irq(BX_NE2K_THIS s.base_irq);
}

//
// read_cr/write_cr - utility routines for handling reads/writes to
// the Command Register
//
uint32_t
bx_ne2k_c::read_cr(void)
{
  uint32_t val = 
    (((unsigned int)(BX_NE2K_THIS s.CR.pgsel    & 0x03u) << 6u) |
	 ((unsigned int)(BX_NE2K_THIS s.CR.rdma_cmd & 0x07u) << 3u) |
	  (unsigned int)(BX_NE2K_THIS s.CR.tx_packet << 2u) |
	  (unsigned int)(BX_NE2K_THIS s.CR.start     << 1u) |
	  (unsigned int)(BX_NE2K_THIS s.CR.stop));
  BX_DEBUG("read CR returns 0x%08x", val);
  return val;
}

void
bx_ne2k_c::write_cr(uint32_t value)
{
  BX_DEBUG ("wrote 0x%02x to CR", value);

  // Validate remote-DMA
  if ((value & 0x38) == 0x00) {
    BX_DEBUG("CR write - invalid rDMA value 0");
    value |= 0x20; /* dma_cmd == 4 is a safe default */
	//value = 0x22; /* dma_cmd == 4 is a safe default */
  }

  // Check for s/w reset
  if (value & 0x01) {
    BX_NE2K_THIS s.ISR.reset = 1;
    BX_NE2K_THIS s.CR.stop   = 1;
  } else {
    BX_NE2K_THIS s.CR.stop = 0;
  }

  BX_NE2K_THIS s.CR.rdma_cmd = (value & 0x38) >> 3;
  
  // If start command issued, the RST bit in the ISR
  // must be cleared
  if (((value & 0x02) && !BX_NE2K_THIS s.CR.start) || (BX_NE2K_THIS s.rtl8019as && !(value & 0x01))) {
    BX_NE2K_THIS s.ISR.reset = 0;
  }

  BX_NE2K_THIS s.CR.start = ((value & 0x02) == 0x02);
  BX_NE2K_THIS s.CR.pgsel = (value & 0xc0) >> 6;

    // Check for send-packet command
    if (BX_NE2K_THIS s.CR.rdma_cmd == 3) {
	// Set up DMA read from receive ring
		BX_NE2K_THIS s.remote_start = BX_NE2K_THIS s.remote_dma =
			BX_NE2K_THIS s.bound_ptr * 256;
		BX_NE2K_THIS s.remote_bytes = *((uint16_t*) &
			BX_NE2K_THIS s.mem[BX_NE2K_THIS s.bound_ptr * 256 + 2 - BX_NE2K_MEMSTART]);
		BX_INFO("Sending buffer #x%x length %d",
			BX_NE2K_THIS s.remote_start,
			BX_NE2K_THIS s.remote_bytes);
    }

  // Check for start-tx
    if ((value & 0x04) && BX_NE2K_THIS s.TCR.loop_cntl) {
		// loopback mode
		if (BX_NE2K_THIS s.TCR.loop_cntl != 1) {
			BX_INFO("Loop mode %d not supported.", BX_NE2K_THIS s.TCR.loop_cntl);
		} else {
			rx_frame (& BX_NE2K_THIS s.mem[BX_NE2K_THIS s.tx_page_start*256 -
				BX_NE2K_MEMSTART],
				BX_NE2K_THIS s.tx_bytes);

			// do a TX interrupt
			// Generate an interrupt if not masked and not one in progress
			if (BX_NE2K_THIS s.IMR.tx_inte && !BX_NE2K_THIS s.ISR.pkt_tx) {
				//LOG_MSG("tx complete interrupt");
				raise_irq();
			}
			BX_NE2K_THIS s.ISR.pkt_tx = 1;
		}
    } else if (value & 0x04) {
		// start-tx and no loopback
		if (!running())
			BX_PANIC(("CR write - tx start, dev in reset"));
	    
		if (BX_NE2K_THIS s.tx_bytes == 0)
			BX_PANIC(("CR write - tx start, tx bytes == 0"));

#ifdef notdef    
    // XXX debug stuff
    printf("packet tx (%d bytes):\t", BX_NE2K_THIS s.tx_bytes);
    for (int i = 0; i < BX_NE2K_THIS s.tx_bytes; i++) {
      printf("%02x ", BX_NE2K_THIS s.mem[BX_NE2K_THIS s.tx_page_start*256 - 
				BX_NE2K_MEMSTART + i]);
      if (i && (((i+1) % 16) == 0)) 
	printf("\t");
    }
    printf("");
#endif

    if (CaptureState & CAPTURE_NETWORK) Capture_WritePacket(true/*send*/,&s.mem[s.tx_page_start*256 - BX_NE2K_MEMSTART],s.tx_bytes);

    // Send the packet to the system driver
	/* TODO: Transmit packet */
    //BX_NE2K_THIS ethdev->sendpkt(& BX_NE2K_THIS s.mem[BX_NE2K_THIS s.tx_page_start*256 - BX_NE2K_MEMSTART], BX_NE2K_THIS s.tx_bytes);
	const bool linkup = NE2K_LinkUp();

	{
#if !defined(OSFREE)
# if C_IPX
		const unsigned char *outptr = NULL;
		unsigned int outlen = 0;
		unsigned int vari = 0;
# endif
#endif

#if !defined(OSFREE)
# if C_IPX
		if (ne2k_ipx_redirect && is_IPX_ethernet_frame(&s.mem[s.tx_page_start*256 - BX_NE2K_MEMSTART], s.tx_bytes, &outptr, &outlen, &vari)) {
			if (ne2k_ipx_highest_variant < vari) ne2k_ipx_highest_variant = vari;
			if (vari == IPX_OLD_LLC/*TODO: Make configurable*//*Best for Windows 95*/) ethernetSendToIPX(outptr, outlen, vari);
		}
		else {
# endif
#endif
			if (linkup) ethernet->SendPacket(&s.mem[s.tx_page_start*256 - BX_NE2K_MEMSTART], s.tx_bytes);
#if !defined(OSFREE)
# if C_IPX
		}
# endif
#endif
	}

	// A DP8390 ignores TXP while a transmission is still in progress; it does
	// not finish the previous frame early. Completing it here raised a second
	// TX-complete IRQ the moment the driver re-enabled IMR, which re-entered
	// the Novell NE2000 MLID's interrupt handler mid-service (Windows 3.1
	// 386 enhanced mode hung under a sustained Packet Burst copy). The bytes
	// above have already gone to the wire; let the pending completion stand.
	if (BX_NE2K_THIS s.tx_timer_active) {
	  return;
	}
	//LOG_MSG("send packet command");
	//s.tx_timer_index = (64 + 96 + 4*8 + BX_NE2K_THIS s.tx_bytes*8)/10;
	s.tx_timer_active = 1;
	s.tx_nolink = !linkup;
	{
		// 10 Mbit/s, or less if the link is slower
		PIC_AddEvent(NE2000_TX_Event,(float)((64 + 96 + 4*8 + BX_NE2K_THIS s.tx_bytes*8)*1000.0/NE2K_GetSpeed()),0);
	}
    // Schedule a timer to trigger a tx-complete interrupt
    // The number of microseconds is the bit-time / 10.
    // The bit-time is the preamble+sfd (64 bits), the
    // inter-frame gap (96 bits), the CRC (4 bytes), and the
    // the number of bits in the frame (s.tx_bytes * 8).
    //

	/* TODO: Code transmit timer */
	/*
    bx_pc_system.activate_timer(BX_NE2K_THIS s.tx_timer_index,
				(64 + 96 + 4*8 + BX_NE2K_THIS s.tx_bytes*8)/10,
				0); // not continuous
	*/
  } // end transmit-start branch

  // Linux probes for an interrupt by setting up a remote-DMA read
  // of 0 bytes with remote-DMA completion interrupts enabled.
  // Detect this here
  if (BX_NE2K_THIS s.CR.rdma_cmd == 0x01 &&
      running() &&
      BX_NE2K_THIS s.remote_bytes == 0) {
    BX_NE2K_THIS s.ISR.rdma_done = 1;
    if (BX_NE2K_THIS s.IMR.rdma_inte) {
		raise_irq();
      //DEV_pic_raise_irq(BX_NE2K_THIS s.base_irq);
    }
  }
}

//
// chipmem_read/chipmem_write - access the 64K private RAM.
// The ne2000 memory is accessed through the data port of
// the asic (offset 0) after setting up a remote-DMA transfer.
// Both byte and word accesses are allowed.
// The first 16 bytes contains the MAC address at even locations,
// and there is 16K of buffer memory starting at 16K
//
uint32_t bx_ne2k_c::chipmem_read(uint32_t address, unsigned int io_len)
{
  uint32_t retval = 0;

  if ((io_len == 2) && (address & 0x1)) 
    BX_PANIC(("unaligned chipmem word read"));

  // ROM'd MAC address
  if (/*(address >=0) && */address <= 31) {
    retval = BX_NE2K_THIS s.macaddr[address];
    if ((io_len == 2u) || (io_len == 4u)) {
      retval |= (unsigned int)(BX_NE2K_THIS s.macaddr[address + 1u] << 8u);
	  if (io_len == 4u) {
			retval |= (unsigned int)(BX_NE2K_THIS s.macaddr[address + 2u] << 16u);
			retval |= (unsigned int)(BX_NE2K_THIS s.macaddr[address + 3u] << 24u);
	  }
    }
    return (retval);
  }

  if ((address >= BX_NE2K_MEMSTART) && (address < BX_NE2K_MEMEND)) {
    retval = BX_NE2K_THIS s.mem[address - BX_NE2K_MEMSTART];
    if ((io_len == 2u) || (io_len == 4u)) {
      retval |= (unsigned int)(BX_NE2K_THIS s.mem[address - BX_NE2K_MEMSTART + 1] << 8u);
    }
	if (io_len == 4u) {
       retval |= (unsigned int)(BX_NE2K_THIS s.mem[address - BX_NE2K_MEMSTART + 2] << 16u);
       retval |= (unsigned int)(BX_NE2K_THIS s.mem[address - BX_NE2K_MEMSTART + 3] << 24u);
    }
    return (retval);
  }

  BX_DEBUG("out-of-bounds chipmem read, %04X", address);

  return (0xff);
}

void 
bx_ne2k_c::chipmem_write(uint32_t address, uint32_t value, unsigned io_len)
{
  if ((io_len == 2) && (address & 0x1)) 
    BX_PANIC(("unaligned chipmem word write"));

  if ((address >= BX_NE2K_MEMSTART) && (address < BX_NE2K_MEMEND)) {
    BX_NE2K_THIS s.mem[address - BX_NE2K_MEMSTART] = value & 0xff;
    if (io_len == 2)
      BX_NE2K_THIS s.mem[address - BX_NE2K_MEMSTART + 1] = value >> 8;
  } else
    BX_DEBUG("out-of-bounds chipmem write, %04X", address);
}

//
// asic_read/asic_write - This is the high 16 bytes of i/o space
// (the lower 16 bytes is for the DS8390). Only two locations
// are used: offset 0, which is used for data transfer, and
// offset 0xf, which is used to reset the device.
// The data transfer port is used to as 'external' DMA to the
// DS8390. The chip has to have the DMA registers set up, and
// after that, insw/outsw instructions can be used to move
// the appropriate number of bytes to/from the device.
//
uint32_t 
bx_ne2k_c::asic_read(uint32_t offset, unsigned int io_len)
{
  uint32_t retval = 0;

  switch (offset) {
  case 0x0:  // Data register
    //
    // A read remote-DMA command must have been issued,
    // and the source-address and length registers must  
    // have been initialised.
    //
    if (io_len > BX_NE2K_THIS s.remote_bytes)
      {
       BX_ERROR("ne2K: dma read underrun iolen=%d remote_bytes=%d",io_len,BX_NE2K_THIS s.remote_bytes);
       //return 0;
      }

    //BX_INFO(("ne2k read DMA: addr=%4x remote_bytes=%d",BX_NE2K_THIS s.remote_dma,BX_NE2K_THIS s.remote_bytes));
    retval = chipmem_read(BX_NE2K_THIS s.remote_dma, io_len);
    //
    // The 8390 bumps the address and decreases the byte count
    // by the selected word size after every access, not by
    // the amount of data requested by the host (io_len).
    //
    BX_NE2K_THIS s.remote_dma += (BX_NE2K_THIS s.DCR.wdsize + 1);
    if (BX_NE2K_THIS s.remote_dma == BX_NE2K_THIS s.page_stop << 8) {
      BX_NE2K_THIS s.remote_dma = BX_NE2K_THIS s.page_start << 8;
    }
    // keep s.remote_bytes from underflowing
    if (BX_NE2K_THIS s.remote_bytes > 1)
      BX_NE2K_THIS s.remote_bytes -= (BX_NE2K_THIS s.DCR.wdsize + 1);
    else
      BX_NE2K_THIS s.remote_bytes = 0;

	// If all bytes have been written, signal remote-DMA complete
	if (BX_NE2K_THIS s.remote_bytes == 0) {
	    BX_NE2K_THIS s.ISR.rdma_done = 1;
	    if (BX_NE2K_THIS s.IMR.rdma_inte) {
			raise_irq();
		//DEV_pic_raise_irq(BX_NE2K_THIS s.base_irq);
		}
	}
    break;

  case 0xf:  // Reset register
    theNE2kDevice->reset(BX_RESET_SOFTWARE);
	//retval=0x1;
    break;

  default:
    BX_INFO("asic read invalid address %04x", (unsigned) offset);
    break;
  }

  return (retval);
}

void
bx_ne2k_c::asic_write(uint32_t offset, uint32_t value, unsigned io_len)
{
  BX_DEBUG("asic write addr=0x%02x, value=0x%04x", (unsigned) offset, (unsigned) value);
  switch (offset) {
  case 0x0:  // Data register - see asic_read for a description

    if ((io_len == 2) && (BX_NE2K_THIS s.DCR.wdsize == 0)) {
      BX_PANIC(("dma write length 2 on byte mode operation"));
      break;
    }

    if (BX_NE2K_THIS s.remote_bytes == 0) {
      BX_ERROR("data port write without remote DMA, ignored");
      break;
    }

    chipmem_write(BX_NE2K_THIS s.remote_dma, value, io_len);
    // is this right ??? asic_read uses DCR.wordsize
    BX_NE2K_THIS s.remote_dma   += io_len;
    if (BX_NE2K_THIS s.remote_dma == BX_NE2K_THIS s.page_stop << 8) {
      BX_NE2K_THIS s.remote_dma = BX_NE2K_THIS s.page_start << 8;
    }

    BX_NE2K_THIS s.remote_bytes -= io_len;
    if (BX_NE2K_THIS s.remote_bytes > BX_NE2K_MEMSIZ)
      BX_NE2K_THIS s.remote_bytes = 0;

    // If all bytes have been written, signal remote-DMA complete
    if (BX_NE2K_THIS s.remote_bytes == 0) {
      BX_NE2K_THIS s.ISR.rdma_done = 1;
      if (BX_NE2K_THIS s.IMR.rdma_inte) {
	  raise_irq();
	  //DEV_pic_raise_irq(BX_NE2K_THIS s.base_irq);
      }
    }
    break;

  case 0xf:  // Reset register
    theNE2kDevice->reset(BX_RESET_SOFTWARE);
    break;

  default: // this is invalid, but happens under win95 device detection
    BX_INFO("asic write invalid address %04x, ignoring", (unsigned) offset);
    break ;
  }
}

//
// page0_read/page0_write - These routines handle reads/writes to
// the 'zeroth' page of the DS8390 register file
//
uint32_t
bx_ne2k_c::page0_read(uint32_t offset, unsigned int io_len)
{
  BX_DEBUG("page 0 read from port %04x, len=%u", (unsigned) offset,
	   (unsigned) io_len);
  if (io_len > 1) {
    BX_ERROR("bad length! page 0 read from port %04x, len=%u", (unsigned) offset,
             (unsigned) io_len); /* encountered with win98 hardware probe */
	return 0;
  }


  switch (offset) {
  case 0x1:  // CLDA0
    return (BX_NE2K_THIS s.local_dma & 0xff);
    break;

  case 0x2:  // CLDA1
    return (unsigned int)(BX_NE2K_THIS s.local_dma >> 8u);
    break;

  case 0x3:  // BNRY
    return (BX_NE2K_THIS s.bound_ptr);
    break;

  case 0x4:  // TSR
    return
       ((unsigned int)(BX_NE2K_THIS s.TSR.ow_coll    << 7u) |
	    (unsigned int)(BX_NE2K_THIS s.TSR.cd_hbeat   << 6u) |
	    (unsigned int)(BX_NE2K_THIS s.TSR.fifo_ur    << 5u) |
	    (unsigned int)(BX_NE2K_THIS s.TSR.no_carrier << 4u) |
	    (unsigned int)(BX_NE2K_THIS s.TSR.aborted    << 3u) |
	    (unsigned int)(BX_NE2K_THIS s.TSR.collided   << 2u) |
	    (unsigned int)(BX_NE2K_THIS s.TSR.tx_ok));
    break;

  case 0x5:  // NCR
    return (BX_NE2K_THIS s.num_coll);
    break;
    
  case 0x6:  // FIFO
    // reading FIFO is only valid in loopback mode
    BX_ERROR(("reading FIFO not supported yet"));
    return (BX_NE2K_THIS s.fifo);
    break;

  case 0x7:  // ISR
    return
       ((unsigned int)(BX_NE2K_THIS s.ISR.reset     << 7u) |
	    (unsigned int)(BX_NE2K_THIS s.ISR.rdma_done << 6u) |
	    (unsigned int)(BX_NE2K_THIS s.ISR.cnt_oflow << 5u) |
	    (unsigned int)(BX_NE2K_THIS s.ISR.overwrite << 4u) |
	    (unsigned int)(BX_NE2K_THIS s.ISR.tx_err    << 3u) |
	    (unsigned int)(BX_NE2K_THIS s.ISR.rx_err    << 2u) |
	    (unsigned int)(BX_NE2K_THIS s.ISR.pkt_tx    << 1u) |
	    (unsigned int)(BX_NE2K_THIS s.ISR.pkt_rx));
    break;
    
  case 0x8:  // CRDA0
    return (BX_NE2K_THIS s.remote_dma & 0xff);
    break;

  case 0x9:  // CRDA1
    return (unsigned int)(BX_NE2K_THIS s.remote_dma >> 8u);
    break;

  case 0xa:  // reserved
    return BX_NE2K_THIS s.rtl8019as ? 'P' : 0xff; // RTL8019AS: ID
    break;

  case 0xb:  // reserved
    if (BX_NE2K_THIS s.rtl8029as) return 'C'; // RTL8029AS: ID
    return BX_NE2K_THIS s.rtl8019as ? 'p' : 0xff; // RTL8019AS: ID
    break;
    
  case 0xc:  // RSR
    return
       ((unsigned int)(BX_NE2K_THIS s.RSR.deferred    << 7u) |
	    (unsigned int)(BX_NE2K_THIS s.RSR.rx_disabled << 6u) |
	    (unsigned int)(BX_NE2K_THIS s.RSR.rx_mbit     << 5u) |
	    (unsigned int)(BX_NE2K_THIS s.RSR.rx_missed   << 4u) |
	    (unsigned int)(BX_NE2K_THIS s.RSR.fifo_or     << 3u) |
	    (unsigned int)(BX_NE2K_THIS s.RSR.bad_falign  << 2u) |
	    (unsigned int)(BX_NE2K_THIS s.RSR.bad_crc     << 1u) |
	    (unsigned int)(BX_NE2K_THIS s.RSR.rx_ok));
    break;
    
  case 0xd:  // CNTR0
    return (BX_NE2K_THIS s.tallycnt_0);
    break;

  case 0xe:  // CNTR1
    return (BX_NE2K_THIS s.tallycnt_1);
    break;

  case 0xf:  // CNTR2
    return (BX_NE2K_THIS s.tallycnt_2);
    break;

  default:
    BX_PANIC("page 0 offset %04x out of range", (unsigned) offset);
  }

  return(0);
}

void
bx_ne2k_c::page0_write(uint32_t offset, uint32_t value, unsigned io_len)
{
  BX_DEBUG("page 0 write to port %04x, len=%u", (unsigned) offset,
	   (unsigned) io_len);

  // It appears to be a common practice to use outw on page0 regs...

  // break up outw into two outb's
  if (io_len == 2) {
    page0_write(offset, (value & 0xff), 1);
    page0_write(offset + 1, ((value >> 8) & 0xff), 1);
    return;
  }

  switch (offset) {
  case 0x1:  // PSTART
    BX_NE2K_THIS s.page_start = value;
    break;

  case 0x2:  // PSTOP
	// BX_INFO(("Writing to PSTOP: %02x", value));
    BX_NE2K_THIS s.page_stop = value;
    break;

  case 0x3:  // BNRY
    BX_NE2K_THIS s.bound_ptr = value;
    break;

  case 0x4:  // TPSR
    BX_NE2K_THIS s.tx_page_start = value;
    break;

  case 0x5:  // TBCR0
    // Clear out low byte and re-insert
    BX_NE2K_THIS s.tx_bytes &= 0xff00;
    BX_NE2K_THIS s.tx_bytes |= (value & 0xff);
    break;

  case 0x6:  // TBCR1
    // Clear out high byte and re-insert
    BX_NE2K_THIS s.tx_bytes &= 0x00ff;
    BX_NE2K_THIS s.tx_bytes |= ((value & 0xff) << 8);
    break;

  case 0x7:  // ISR
    value &= 0x7f;  // clear RST bit - status-only bit
    // All other values are cleared iff the ISR bit is 1
    BX_NE2K_THIS s.ISR.pkt_rx    &= ~((bx_bool)((value & 0x01) == 0x01));
	BX_NE2K_THIS s.ISR.pkt_tx    &= ~((bx_bool)((value & 0x02) == 0x02));
    BX_NE2K_THIS s.ISR.rx_err    &= ~((bx_bool)((value & 0x04) == 0x04));
    BX_NE2K_THIS s.ISR.tx_err    &= ~((bx_bool)((value & 0x08) == 0x08));
    BX_NE2K_THIS s.ISR.overwrite &= ~((bx_bool)((value & 0x10) == 0x10));
    BX_NE2K_THIS s.ISR.cnt_oflow &= ~((bx_bool)((value & 0x20) == 0x20));
    BX_NE2K_THIS s.ISR.rdma_done &= ~((bx_bool)((value & 0x40) == 0x40));
    value = ((unsigned int)(BX_NE2K_THIS s.ISR.rdma_done << 6u) |
             (unsigned int)(BX_NE2K_THIS s.ISR.cnt_oflow << 5u) |
             (unsigned int)(BX_NE2K_THIS s.ISR.overwrite << 4u) |
             (unsigned int)(BX_NE2K_THIS s.ISR.tx_err    << 3u) |
             (unsigned int)(BX_NE2K_THIS s.ISR.rx_err    << 2u) |
             (unsigned int)(BX_NE2K_THIS s.ISR.pkt_tx    << 1u) |
             (unsigned int)(BX_NE2K_THIS s.ISR.pkt_rx));
    value &= ((unsigned int)(BX_NE2K_THIS s.IMR.rdma_inte  << 6u) |
              (unsigned int)(BX_NE2K_THIS s.IMR.cofl_inte  << 5u) |
              (unsigned int)(BX_NE2K_THIS s.IMR.overw_inte << 4u) |
              (unsigned int)(BX_NE2K_THIS s.IMR.txerr_inte << 3u) |
              (unsigned int)(BX_NE2K_THIS s.IMR.rxerr_inte << 2u) |
              (unsigned int)(BX_NE2K_THIS s.IMR.tx_inte    << 1u) |
              (unsigned int)(BX_NE2K_THIS s.IMR.rx_inte));
    if (value == 0)
	  lower_irq();
      //DEV_pic_lower_irq(BX_NE2K_THIS s.base_irq);
    break;

  case 0x8:  // RSAR0
    // Clear out low byte and re-insert
    BX_NE2K_THIS s.remote_start &= 0xff00u;
    BX_NE2K_THIS s.remote_start |= (value & 0xffu);
    BX_NE2K_THIS s.remote_dma = BX_NE2K_THIS s.remote_start;
    break;

  case 0x9:  // RSAR1
    // Clear out high byte and re-insert
    BX_NE2K_THIS s.remote_start &= 0x00ffu;
    BX_NE2K_THIS s.remote_start |= ((value & 0xffu) << 8u);
    BX_NE2K_THIS s.remote_dma = BX_NE2K_THIS s.remote_start;
    break;

  case 0xa:  // RBCR0
    // Clear out low byte and re-insert
    BX_NE2K_THIS s.remote_bytes &= 0xff00u;
    BX_NE2K_THIS s.remote_bytes |= (value & 0xffu);
    break;

  case 0xb:  // RBCR1
    // Clear out high byte and re-insert
    BX_NE2K_THIS s.remote_bytes &= 0x00ffu;
    BX_NE2K_THIS s.remote_bytes |= ((value & 0xffu) << 8u);
    break;

  case 0xc:  // RCR
    // Check if the reserved bits are set
    if (value & 0xc0)
      BX_INFO(("RCR write, reserved bits set"));

    // Set all other bit-fields
    BX_NE2K_THIS s.RCR.errors_ok = ((value & 0x01u) == 0x01u);
    BX_NE2K_THIS s.RCR.runts_ok  = ((value & 0x02u) == 0x02u);
    BX_NE2K_THIS s.RCR.broadcast = ((value & 0x04u) == 0x04u);
    BX_NE2K_THIS s.RCR.multicast = ((value & 0x08u) == 0x08u);
    BX_NE2K_THIS s.RCR.promisc   = ((value & 0x10u) == 0x10u);
    BX_NE2K_THIS s.RCR.monitor   = ((value & 0x20u) == 0x20u);

    // Monitor bit is a little suspicious...
    if (value & 0x20)
      BX_INFO(("RCR write, monitor bit set!"));
    break;

  case 0xd:  // TCR
    // Check reserved bits
    if (value & 0xe0)
      BX_ERROR(("TCR write, reserved bits set"));

    // Test loop mode (not supported)
    if (value & 0x06) {
      BX_NE2K_THIS s.TCR.loop_cntl = (value & 0x6) >> 1;
      BX_INFO("TCR write, loop mode %d not supported", BX_NE2K_THIS s.TCR.loop_cntl);
    } else {
      BX_NE2K_THIS s.TCR.loop_cntl = 0;
    }

    // Inhibit-CRC not supported.
    if (value & 0x01)
      BX_PANIC(("TCR write, inhibit-CRC not supported"));

    // Auto-transmit disable very suspicious
    if (value & 0x08)
      BX_PANIC(("TCR write, auto transmit disable not supported"));

    // Allow collision-offset to be set, although not used
    BX_NE2K_THIS s.TCR.coll_prio = ((value & 0x08) == 0x08);
    break;

  case 0xe:  // DCR
    // the loopback mode is not supported yet
    if (!(value & 0x08)) {
      BX_ERROR(("DCR write, loopback mode selected"));
    }
    // It is questionable to set longaddr and auto_rx, since they
    // aren't supported on the ne2000. Print a warning and continue
    if (value & 0x04)
      BX_INFO(("DCR write - LAS set ???"));
    if (value & 0x10)
      BX_INFO(("DCR write - AR set ???"));

    // Set other values.
    BX_NE2K_THIS s.DCR.wdsize   = ((value & 0x01) == 0x01);
    BX_NE2K_THIS s.DCR.endian   = ((value & 0x02) == 0x02);
    BX_NE2K_THIS s.DCR.longaddr = ((value & 0x04) == 0x04); // illegal ?
    BX_NE2K_THIS s.DCR.loop     = ((value & 0x08) == 0x08);
    BX_NE2K_THIS s.DCR.auto_rx  = ((value & 0x10) == 0x10); // also illegal ?
    BX_NE2K_THIS s.DCR.fifo_size = (value & 0x50) >> 5;
    break;

  case 0xf:  // IMR
  {
      // Check for reserved bit
      if(value & 0x80)
          BX_ERROR(("IMR write, reserved bit set"));

      // Set other values
      BX_NE2K_THIS s.IMR.rx_inte    = (value & 0x01) > 0;
      BX_NE2K_THIS s.IMR.tx_inte    = (value & 0x02) > 0;
      BX_NE2K_THIS s.IMR.rxerr_inte = (value & 0x04) > 0;
      BX_NE2K_THIS s.IMR.txerr_inte = (value & 0x08) > 0;
      BX_NE2K_THIS s.IMR.overw_inte = (value & 0x10) > 0;
      BX_NE2K_THIS s.IMR.cofl_inte  = (value & 0x20) > 0;
      BX_NE2K_THIS s.IMR.rdma_inte  = (value & 0x40) > 0;

      uint32_t value2 =
         ((uint32_t)(BX_NE2K_THIS s.ISR.rdma_done << 6u) |
          (uint32_t)(BX_NE2K_THIS s.ISR.cnt_oflow << 5u) |
          (uint32_t)(BX_NE2K_THIS s.ISR.overwrite << 4u) |
          (uint32_t)(BX_NE2K_THIS s.ISR.tx_err << 3u) |
          (uint32_t)(BX_NE2K_THIS s.ISR.rx_err << 2u) |
          (uint32_t)(BX_NE2K_THIS s.ISR.pkt_tx << 1u) |
          (uint32_t)(BX_NE2K_THIS s.ISR.pkt_rx));

      if((value & value2 & 0x7f) != 0) {
          LOG_MSG("NE2000 IMR write: IRQ reasserted");
          raise_irq();
      }
      else
          lower_irq();
      break;
  }
  default:
    BX_PANIC("page 0 write, bad offset %0x", offset);
  }
}


//
// page1_read/page1_write - These routines handle reads/writes to
// the first page of the DS8390 register file
//
uint32_t
bx_ne2k_c::page1_read(uint32_t offset, unsigned int io_len)
{
  BX_DEBUG("page 1 read from port %04x, len=%u", (unsigned) offset,
	   (unsigned) io_len);
  if (io_len > 1)
    BX_PANIC("bad length! page 1 read from port %04x, len=%u", (unsigned) offset,
             (unsigned) io_len);

  switch (offset) {
  case 0x1:  // PAR0-5
  case 0x2:
  case 0x3:
  case 0x4:
  case 0x5:
  case 0x6:
    return (BX_NE2K_THIS s.physaddr[offset - 1]);
    break;

  case 0x7:  // CURR
      BX_DEBUG("returning current page: %02x", (BX_NE2K_THIS s.curr_page));
    return (BX_NE2K_THIS s.curr_page);

  case 0x8:  // MAR0-7
  case 0x9:
  case 0xa:
  case 0xb:
  case 0xc:
  case 0xd:
  case 0xe:
  case 0xf:
    return (BX_NE2K_THIS s.mchash[offset - 8]);
    break;

  default:
    BX_PANIC("page 1 r offset %04x out of range", (unsigned) offset);
  }

  return (0);
}

void
bx_ne2k_c::page1_write(uint32_t offset, uint32_t value, unsigned io_len)
{
    (void)io_len;//UNUSED
  BX_DEBUG("page 1 w offset %04x", (unsigned) offset);
  switch (offset) {
  case 0x1:  // PAR0-5
  case 0x2:
  case 0x3:
  case 0x4:
  case 0x5:
  case 0x6:
    BX_NE2K_THIS s.physaddr[offset - 1] = value;
    break;
    
  case 0x7:  // CURR
    BX_NE2K_THIS s.curr_page = value;
    break;

  case 0x8:  // MAR0-7
  case 0x9:
  case 0xa:
  case 0xb:
  case 0xc:
  case 0xd:
  case 0xe:
  case 0xf:
    BX_NE2K_THIS s.mchash[offset - 8] = value;
    break;

  default:
    BX_PANIC("page 1 w offset %04x out of range", (unsigned) offset);
  }  
}


//
// page2_read/page2_write - These routines handle reads/writes to
// the second page of the DS8390 register file
//
uint32_t
bx_ne2k_c::page2_read(uint32_t offset, unsigned int io_len)
{
  BX_DEBUG("page 2 read from port %04x, len=%u", (unsigned) offset, (unsigned) io_len);

  if (io_len > 1)
    BX_PANIC("bad length!  page 2 read from port %04x, len=%u", (unsigned) offset, (unsigned) io_len);

  switch (offset) {
  case 0x1:  // PSTART
    return (BX_NE2K_THIS s.page_start);
    break;

  case 0x2:  // PSTOP
    return (BX_NE2K_THIS s.page_stop);
    break;

  case 0x3:  // Remote Next-packet pointer
    return (BX_NE2K_THIS s.rempkt_ptr);
    break;

  case 0x4:  // TPSR
    return (BX_NE2K_THIS s.tx_page_start);
    break;

  case 0x5:  // Local Next-packet pointer
    return (BX_NE2K_THIS s.localpkt_ptr);
    break;

  case 0x6:  // Address counter (upper)
    return (unsigned int)(BX_NE2K_THIS s.address_cnt >> 8u);
    break;

  case 0x7:  // Address counter (lower)
    return (unsigned int)(BX_NE2K_THIS s.address_cnt & 0xff);
    break;

  case 0x8:  // Reserved
  case 0x9:
  case 0xa:
  case 0xb:
    BX_ERROR("reserved read - page 2, 0x%02x", (unsigned) offset);
    return (0xff);
    break;

  case 0xc:  // RCR
    return
       ((unsigned int)(BX_NE2K_THIS s.RCR.monitor   << 5u) |
	    (unsigned int)(BX_NE2K_THIS s.RCR.promisc   << 4u) |
	    (unsigned int)(BX_NE2K_THIS s.RCR.multicast << 3u) |
	    (unsigned int)(BX_NE2K_THIS s.RCR.broadcast << 2u) |
	    (unsigned int)(BX_NE2K_THIS s.RCR.runts_ok  << 1u) |
	    (unsigned int)(BX_NE2K_THIS s.RCR.errors_ok));
    break;

  case 0xd:  // TCR
    return
       ((unsigned int)(BX_NE2K_THIS s.TCR.coll_prio         << 4u) |
	    (unsigned int)(BX_NE2K_THIS s.TCR.ext_stoptx        << 3u) |
	   ((unsigned int)(BX_NE2K_THIS s.TCR.loop_cntl & 0x3u) << 1u) |
	    (unsigned int)(BX_NE2K_THIS s.TCR.crc_disable));
    break;

  case 0xe:  // DCR
    return
      (((unsigned int)(BX_NE2K_THIS s.DCR.fifo_size & 0x3) << 5u) |
	    (unsigned int)(BX_NE2K_THIS s.DCR.auto_rx          << 4u) |
	    (unsigned int)(BX_NE2K_THIS s.DCR.loop             << 3u) |
	    (unsigned int)(BX_NE2K_THIS s.DCR.longaddr         << 2u) |
	    (unsigned int)(BX_NE2K_THIS s.DCR.endian           << 1u) |
	    (unsigned int)(BX_NE2K_THIS s.DCR.wdsize));
    break;

  case 0xf:  // IMR
    return
       ((unsigned int)(BX_NE2K_THIS s.IMR.rdma_inte  << 6u) |
	    (unsigned int)(BX_NE2K_THIS s.IMR.cofl_inte  << 5u) |
	    (unsigned int)(BX_NE2K_THIS s.IMR.overw_inte << 4u) |
	    (unsigned int)(BX_NE2K_THIS s.IMR.txerr_inte << 3u) |
	    (unsigned int)(BX_NE2K_THIS s.IMR.rxerr_inte << 2u) |
	    (unsigned int)(BX_NE2K_THIS s.IMR.tx_inte    << 1u) |
	   (unsigned int) (BX_NE2K_THIS s.IMR.rx_inte));
    break;

  default:
    BX_PANIC("page 2 offset %04x out of range", (unsigned) offset);
  }

  return (0);
}

void
bx_ne2k_c::page2_write(uint32_t offset, uint32_t value, unsigned io_len)
{
    (void)io_len;//UNUSED
  // Maybe all writes here should be BX_PANIC()'d, since they
  // affect internal operation, but let them through for now
  // and print a warning.
  if (offset != 0)
    BX_ERROR(("page 2 write ?"));

  switch (offset) {
  case 0x1:  // CLDA0
    // Clear out low byte and re-insert
    BX_NE2K_THIS s.local_dma &= 0xff00;
    BX_NE2K_THIS s.local_dma |= (value & 0xff);
    break;

  case 0x2:  // CLDA1
    // Clear out high byte and re-insert
    BX_NE2K_THIS s.local_dma &= 0x00ff;
    BX_NE2K_THIS s.local_dma |= ((value & 0xff) << 8u);
    break;

  case 0x3:  // Remote Next-pkt pointer
    BX_NE2K_THIS s.rempkt_ptr = value;
    break;

  case 0x4:
    BX_PANIC(("page 2 write to reserved offset 4"));
    break;

  case 0x5:  // Local Next-packet pointer
    BX_NE2K_THIS s.localpkt_ptr = value;
    break;

  case 0x6:  // Address counter (upper)
    // Clear out high byte and re-insert
    BX_NE2K_THIS s.address_cnt &= 0x00ff;
    BX_NE2K_THIS s.address_cnt |= ((value & 0xff) << 8);
    break;

  case 0x7:  // Address counter (lower)
    // Clear out low byte and re-insert
    BX_NE2K_THIS s.address_cnt &= 0xff00;
    BX_NE2K_THIS s.address_cnt |= (value & 0xff);
    break;

  case 0x8:
  case 0x9:
  case 0xa:
  case 0xb:
  case 0xc:
  case 0xd:
  case 0xe:
  case 0xf:
    BX_PANIC("page 2 write to reserved offset %0x", offset);
    break;
   
  default:
    BX_PANIC("page 2 write, illegal offset %0x", offset);
    break;
  }
}
  
//
// page3_read/page3_write - configuration registers of the RTL8019AS, a
// common clone, and of the RTL8029AS, which has less of them. The original NE2000 does not have them, but it cannot tell
// whether there is a link.
//
#define RTL_CONFIG0_PNPJP   0x10u // Plug & Play mode
#define RTL_CONFIG0_JP      0x08u // jumper mode
#define RTL_CONFIG0_BNC     0x04u // 10Base2 selected. With auto detect: no link on 10BaseT
#define RTL_CONFIG1_IRQEN   0x80u
#define RTL_CONFIG2_PL      0xC0u // media: 0=auto detect 1=10BaseT without link test 2=10Base5 3=10Base2
#define RTL_CONFIG2_BSELB   0x20u // boot ROM disabled
#define RTL_CONFIG3_PNP     0x80u // Plug & Play mode
#define RTL_CONFIG3_FUDUP   0x40u
#define RTL_CONFIG3_LEDS0   0x10u // LED0 shows the link
#define RTL_CONFIG3_SLEEP   0x04u
#define RTL_CONFIG3_PWRDN   0x02u // power down
#define RTL_CONFIG3_ACTIVEB 0x01u // not activated by Plug & Play

// Link status that the guest sees
static bool NE2K_LinkUp(void) {
  if (theNE2kDevice->s.rtl_config3 & RTL_CONFIG3_PWRDN) return false;
  if (ne2k_ipx_redirect) return true; // the IPX tunnel is connected
  return ethernet->IsLinkUp();
}

uint32_t
bx_ne2k_c::page3_read(uint32_t offset, unsigned int io_len)
{
    (void)io_len;//UNUSED
  if (!BX_NE2K_THIS s.rtl8019as) {
    BX_DEBUG("page 3 read, this card does not have it");
    return (0xff);
  }

  switch (offset) {
  case 0x1:  // 9346CR
    return BX_NE2K_THIS s.rtl_eecr;

  case 0x3:  // CONFIG0
  {
    const unsigned int pl = (BX_NE2K_THIS s.rtl_config2 & RTL_CONFIG2_PL) >> 6u;
    const bool bnc = (pl == 3) || (pl == 0 && !NE2K_LinkUp());
    unsigned int val = bnc ? RTL_CONFIG0_BNC : 0u;

    if (BX_NE2K_THIS s.pnp) val |= RTL_CONFIG0_PNPJP;
    else if (!BX_NE2K_THIS s.rtl8029as) val |= RTL_CONFIG0_JP;
    return val;
  }

  case 0x4:  // CONFIG1: IRQ, I/O base
  {
    static const uint8_t irqs[8] = {9,3,4,5,10,11,12,15};
    unsigned int val = RTL_CONFIG1_IRQEN;

    if (BX_NE2K_THIS s.rtl8029as) return (0); // does not have it
    for (unsigned int i=0;i < 8;i++) {
      if (irqs[i] == BX_NE2K_THIS s.base_irq) val |= i << 4u;
    }
    if (BX_NE2K_THIS s.base_address >= 0x300) val |= (BX_NE2K_THIS s.base_address - 0x300u) >> 5u;
    else val |= 8u | ((BX_NE2K_THIS s.base_address - 0x200u) >> 5u);
    return val;
  }

  case 0x5:  // CONFIG2
    return BX_NE2K_THIS s.rtl_config2;

  case 0x6:  // CONFIG3
    return BX_NE2K_THIS s.rtl_config3 | (BX_NE2K_THIS s.pnp ? RTL_CONFIG3_PNP : 0u) |
      (BX_NE2K_THIS s.active ? 0u : RTL_CONFIG3_ACTIVEB);

  default:   // BPAGE, CSNSAV, INTR, CONFIG4, reserved
    return (0);
  }
}

void
bx_ne2k_c::page3_write(uint32_t offset, uint32_t value, unsigned io_len)
{
    (void)io_len;//UNUSED
  if (!BX_NE2K_THIS s.rtl8019as) {
    BX_DEBUG("page 3 write, this card does not have it");
    return;
  }

  switch (offset) {
  case 0x1:  // 9346CR
    if ((value & 0xc0) == 0x40) { // auto-load, back to normal when finished
      BX_NE2K_THIS s.rtl_config2 = RTL_CONFIG2_BSELB;
      BX_NE2K_THIS s.rtl_config3 = RTL_CONFIG3_LEDS0;
      value = 0;
    }
    BX_NE2K_THIS s.rtl_eecr = value & 0xce;
    break;

  case 0x5:  // CONFIG2
    if ((BX_NE2K_THIS s.rtl_eecr & 0xc0) == 0xc0)
      BX_NE2K_THIS s.rtl_config2 = (BX_NE2K_THIS s.rtl_config2 & ~RTL_CONFIG2_PL) | (value & RTL_CONFIG2_PL);
    break;

  case 0x6:  // CONFIG3
    if ((BX_NE2K_THIS s.rtl_eecr & 0xc0) == 0xc0) {
      const uint8_t mask = RTL_CONFIG3_FUDUP | RTL_CONFIG3_SLEEP | RTL_CONFIG3_PWRDN;
      BX_NE2K_THIS s.rtl_config3 = (BX_NE2K_THIS s.rtl_config3 & ~mask) | (value & mask);
    }
    break;

  default:   // the others are read only, or for boot ROM and clock
    break;
  }
}

//
// tx_timer_handler/tx_timer
//
void
bx_ne2k_c::tx_timer_handler(void *this_ptr)
{
  bx_ne2k_c *class_ptr = (bx_ne2k_c *) this_ptr;

  class_ptr->tx_timer();
}

void
bx_ne2k_c::tx_timer(void)
{
  BX_DEBUG(("tx_timer"));
  BX_NE2K_THIS s.TSR.tx_ok = 1;
  // No link: carrier sense lost. The DP8390 does not abort the transmission then, and it is not a
  // transmit error (only excessive collisions and FIFO underrun are). The Windows 98 driver sends
  // a frame again at once, without end, if there is a transmit error.
  BX_NE2K_THIS s.TSR.no_carrier = BX_NE2K_THIS s.tx_nolink;
  // Generate an interrupt if not masked and not one in progress
  if (BX_NE2K_THIS s.IMR.tx_inte && !BX_NE2K_THIS s.ISR.pkt_tx) {
		//LOG_MSG("tx complete interrupt");
	  raise_irq();
    //DEV_pic_raise_irq(BX_NE2K_THIS s.base_irq);
  } //else 	  LOG_MSG("no tx complete interrupt");
  BX_NE2K_THIS s.ISR.pkt_tx = 1;
  BX_NE2K_THIS s.tx_timer_active = 0;
}


//
// read_handler/read - i/o 'catcher' function called from BOCHS
// mainline when the CPU attempts a read in the i/o space registered
// by this ne2000 instance
//
uint32_t bx_ne2k_c::read_handler(void *this_ptr, uint32_t address, unsigned io_len)
{
#if !BX_USE_NE2K_SMF
  bx_ne2k_c *class_ptr = (bx_ne2k_c *) this_ptr;

  return( class_ptr->read(address, io_len) );
}

uint32_t bx_ne2k_c::read(uint32_t address, unsigned io_len)
{
#else
  UNUSED(this_ptr);
#endif  // !BX_USE_NE2K_SMF
  BX_DEBUG("read addr %x, len %d", address, io_len);
  uint32_t retval = 0;
  unsigned int offset = (unsigned int)address - (unsigned int)(BX_NE2K_THIS s.base_address);

  // Realtek: 10h-17h is the data port, 18h-1Fh the reset port
  if (BX_NE2K_THIS s.rtl8019as && offset >= 0x10) offset = (offset < 0x18) ? 0x10 : 0x1f;

  // the registers are 8 bits wide, the bus splits larger accesses
  if (offset < 0x10 && io_len > 1) {
    for (unsigned int i=0;i < io_len;i++) retval |= (read(address+i,1) & 0xff) << (i*8u);
    return retval;
  }

  if (offset >= 0x10) {
    retval = asic_read(offset - 0x10, io_len);
  } else if (offset == 0x00) {
    retval = read_cr();
  } else {
    switch (BX_NE2K_THIS s.CR.pgsel) {
    case 0x00:
      retval = page0_read(offset, io_len);
      break;

    case 0x01:
      retval = page1_read(offset, io_len);
      break;

    case 0x02:
      retval = page2_read(offset, io_len);
      break;

    case 0x03:
      retval = page3_read(offset, io_len);
      break;

    default:
      BX_PANIC("ne2K: unknown value of pgsel in read - %d",
	       BX_NE2K_THIS s.CR.pgsel);
    }
  }

  return (retval);
}

//
// write_handler/write - i/o 'catcher' function called from BOCHS
// mainline when the CPU attempts a write in the i/o space registered
// by this ne2000 instance
//
void
bx_ne2k_c::write_handler(void *this_ptr, uint32_t address, uint32_t value, 
			 unsigned io_len)
{
#if !BX_USE_NE2K_SMF
  bx_ne2k_c *class_ptr = (bx_ne2k_c *) this_ptr;
  
  class_ptr->write(address, value, io_len);
}

void
bx_ne2k_c::write(uint32_t address, uint32_t value, unsigned io_len)
{
#else
  UNUSED(this_ptr);
#endif  // !BX_USE_NE2K_SMF
  BX_DEBUG("write with length %d", io_len);
  unsigned int offset = (unsigned int)address - (unsigned int)(BX_NE2K_THIS s.base_address);

  // Realtek: 10h-17h is the data port, 18h-1Fh the reset port
  if (BX_NE2K_THIS s.rtl8019as && offset >= 0x10) offset = (offset < 0x18) ? 0x10 : 0x1f;

  // the registers are 8 bits wide, the bus splits larger accesses. The last byte can be for the data port.
  if (offset < 0x10 && io_len > 1) {
    for (unsigned int i=0;i < io_len;i++) write(address+i,(value >> (i*8u)) & 0xff,1);
    return;
  }

  //
  // The high 16 bytes of i/o space are for the ne2000 asic -
  //  the low 16 bytes are for the DS8390, with the current
  //  page being selected by the PS0,PS1 registers in the
  //  command register
  //
  if (offset >= 0x10) {
    asic_write(offset - 0x10, value, io_len);
	} else if (offset == 0x00) {
    write_cr(value);
  } else {
    switch (BX_NE2K_THIS s.CR.pgsel) {
    case 0x00:
      page0_write(offset, value, io_len);
      break;

    case 0x01:
      page1_write(offset, value, io_len);
      break;

    case 0x02:
      page2_write(offset, value, io_len);
      break;

    case 0x03:
      page3_write(offset, value, io_len);
      break;

    default:
      BX_PANIC("ne2K: unknown value of pgsel in write - %d",
	       BX_NE2K_THIS s.CR.pgsel);
    }
  }
}


/*
 * mcast_index() - return the 6-bit index into the multicast
 * table. Stolen unashamedly from FreeBSD's if_ed.c
 */
unsigned
bx_ne2k_c::mcast_index(const void *dst)
{
#define POLYNOMIAL 0x04c11db6
  unsigned long crc = 0xffffffffL;
  int carry, i, j;
  unsigned char b;
  unsigned char *ep = (unsigned char *) dst;

  for (i = 6; --i >= 0;) {
      b = *ep++;
      for (j = 8; --j >= 0;) {
          carry = ((crc & 0x80000000L) ? 1 : 0) ^ (b & 0x01);
          crc <<= 1;
          b >>= 1;
          if (carry)
              crc = ((crc ^ POLYNOMIAL) | (unsigned int)carry);
      }
  }

  return (uint32_t)((crc & 0xfffffffful) >> 26ul); /* WARNING: Caller directly uses our 6-bit return as index. If not truncated, will cause a segfault */
#undef POLYNOMIAL
}

/*
 * Callback from the eth system driver when a frame has arrived
 */
/*
void
bx_ne2k_c::rx_handler(void *arg, const void *buf, unsigned len)
{
    // BX_DEBUG(("rx_handler with length %d", len));
  bx_ne2k_c *class_ptr = (bx_ne2k_c *) arg;
  if(
  class_ptr->rx_frame(buf, len);
}
*/
/*
 * rx_frame() - called by the platform-specific code when an
 * ethernet frame has been received. The destination address
 * is tested to see if it should be accepted, and if the
 * rx ring has enough room, it is copied into it and
 * the receive process is updated
 */
void
bx_ne2k_c::rx_frame(const void *buf, unsigned io_len)
{
  int pages;
  int avail;
  unsigned idx;
//  int wrapped;
  int nextpage;
  unsigned char pkthdr[4];
  unsigned char *pktbuf = (unsigned char *) buf;
  unsigned char *startptr;
  static unsigned char bcast_addr[6] = {0xff,0xff,0xff,0xff,0xff,0xff};

  if (CaptureState & CAPTURE_NETWORK) Capture_WritePacket(false/*send*/,pktbuf,io_len);

  if(io_len != 60) {
	BX_DEBUG("rx_frame with length %d", io_len);
  }

	//LOG_MSG("stop=%d, pagestart=%x, dcr_loop=%x, tcr_loopcntl=%x",
	//	BX_NE2K_THIS s.CR.stop, BX_NE2K_THIS s.page_start,
	//	BX_NE2K_THIS s.DCR.loop, BX_NE2K_THIS s.TCR.loop_cntl);
  if ((BX_NE2K_THIS s.CR.stop != 0) ||
      (BX_NE2K_THIS s.page_start == 0) /*||
      ((BX_NE2K_THIS s.DCR.loop == 0) &&
       (BX_NE2K_THIS s.TCR.loop_cntl != 0))*/) {
    return;
  }

  // Add the pkt header + CRC to the length, and work
  // out how many 256-byte pages the frame would occupy
  pages = (int)((io_len + 4u + 4u + 255u)/256u);

  if (BX_NE2K_THIS s.curr_page < BX_NE2K_THIS s.bound_ptr) {
    avail = BX_NE2K_THIS s.bound_ptr - BX_NE2K_THIS s.curr_page;    
  } else {
    avail = (BX_NE2K_THIS s.page_stop - BX_NE2K_THIS s.page_start) -
      (BX_NE2K_THIS s.curr_page - BX_NE2K_THIS s.bound_ptr);
//    wrapped = 1;
  }

  // Avoid getting into a buffer overflow condition by not attempting
  // to do partial receives. The emulation to handle this condition
  // seems particularly painful.
  if ((avail < pages) 
#if BX_NE2K_NEVER_FULL_RING
      || (avail == pages)
#endif
      ) {
	BX_DEBUG("no space");
    return;
  }

  if ((io_len < 40/*60*/) && !BX_NE2K_THIS s.RCR.runts_ok) {
    BX_DEBUG("rejected small packet, length %d", io_len);
    return;
  }
  // some computers don't care...
  if (io_len < 60) io_len=60;

  // Do address filtering if not in promiscuous mode
  if (! BX_NE2K_THIS s.RCR.promisc) {
    if (!memcmp(buf, bcast_addr, 6)) {
      if (!BX_NE2K_THIS s.RCR.broadcast) {
	return;
      }
    } else if (pktbuf[0] & 0x01) {
	if (! BX_NE2K_THIS s.RCR.multicast) {
	    return;
	}
      idx = mcast_index(buf);
      if (!(BX_NE2K_THIS s.mchash[idx >> 3] & (1 << (idx & 0x7)))) {
	return;
      }
    } else if (0 != memcmp(buf, BX_NE2K_THIS s.physaddr, 6)) {
      return;
    }
  } else {
      BX_DEBUG(("rx_frame promiscuous receive"));
  }

    BX_INFO("rx_frame %d to %x:%x:%x:%x:%x:%x from %x:%x:%x:%x:%x:%x",
  	   io_len,
  	   pktbuf[0], pktbuf[1], pktbuf[2], pktbuf[3], pktbuf[4], pktbuf[5],
  	   pktbuf[6], pktbuf[7], pktbuf[8], pktbuf[9], pktbuf[10], pktbuf[11]);

  nextpage = BX_NE2K_THIS s.curr_page + pages;
  if (nextpage >= BX_NE2K_THIS s.page_stop) {
    nextpage -= BX_NE2K_THIS s.page_stop - BX_NE2K_THIS s.page_start;
  }

  // Setup packet header
  pkthdr[0] = 0;	// rx status - old behavior
  pkthdr[0] = 1;        // Probably better to set it all the time
                        // rather than set it to 0, which is clearly wrong.
  if (pktbuf[0] & 0x01) {
    pkthdr[0] |= 0x20;  // rx status += multicast packet
  }
  pkthdr[1] = nextpage;	// ptr to next packet
  pkthdr[2] = (io_len + 4) & 0xff;	// length-low
  pkthdr[3] = (io_len + 4) >> 8;	// length-hi

  // copy into buffer, update curpage, and signal interrupt if config'd
  startptr = & BX_NE2K_THIS s.mem[BX_NE2K_THIS s.curr_page * 256 -
			       BX_NE2K_MEMSTART];
  if ((nextpage > BX_NE2K_THIS s.curr_page) ||
      ((BX_NE2K_THIS s.curr_page + pages) == BX_NE2K_THIS s.page_stop)) {
    memcpy(startptr, pkthdr, 4);
    memcpy(startptr + 4, buf, io_len);
    BX_NE2K_THIS s.curr_page = nextpage;
  } else {
    unsigned int endbytes = (unsigned int)(BX_NE2K_THIS s.page_stop - BX_NE2K_THIS s.curr_page) 
      * 256u;
    memcpy(startptr, pkthdr, 4);
    memcpy(startptr + 4, buf, (size_t)(endbytes - 4u));
    startptr = & BX_NE2K_THIS s.mem[BX_NE2K_THIS s.page_start * 256u -
				 BX_NE2K_MEMSTART];
    memcpy(startptr, (void *)(pktbuf + endbytes - 4u),
	   (size_t)(io_len - endbytes + 8u));
    BX_NE2K_THIS s.curr_page = nextpage;
  }
  
  BX_NE2K_THIS s.RSR.rx_ok = 1;
  if (pktbuf[0] & 0x80) {
    BX_NE2K_THIS s.RSR.rx_mbit = 1;
  }

  BX_NE2K_THIS s.ISR.pkt_rx = 1;

  if (BX_NE2K_THIS s.IMR.rx_inte) {
	//LOG_MSG("packet rx interrupt");
	  raise_irq();
    //DEV_pic_raise_irq(BX_NE2K_THIS s.base_irq);
  } //else LOG_MSG("no packet rx interrupt");

}

//uint8_t macaddr[6] = { 0xAC, 0xDE, 0x48, 0x8E, 0x89, 0x19 };

Bitu dosbox_read(Bitu port, Bitu len) {
	Bitu retval = theNE2kDevice->read((uint32_t)port,(unsigned int)len);
	//LOG_MSG("ne2k rd port %x val %4x len %d page %d, CS:IP %8x:%8x",
	//	port, retval, len, theNE2kDevice->s.CR.pgsel,SegValue(cs),reg_eip);
	return retval;
}
void dosbox_write(Bitu port, Bitu val, Bitu len) {
	//LOG_MSG("ne2k wr port %x val %4x len %d page %d, CS:IP %8x:%8x",
	//	port, val, len,theNE2kDevice->s.CR.pgsel,SegValue(cs),reg_eip);
	theNE2kDevice->write((uint32_t)port, (uint32_t)val, (unsigned int)len);
}

void bx_ne2k_c::init()
{
  //BX_DEBUG(("Init $Id: ne2k.cc,v 1.56.2.1 2004/02/02 22:37:22 cbothamy Exp $"));

  // Read in values from config file
  //BX_NE2K_THIS s.base_address = 0x300;
  //BX_NE2K_THIS s.base_irq     = 3;
  /*
  if (BX_NE2K_THIS s.tx_timer_index == BX_NULL_TIMER_HANDLE) {
    BX_NE2K_THIS s.tx_timer_index =
      bx_pc_system.register_timer(this, tx_timer_handler, 0,
                                  0,0, "ne2k"); // one-shot, inactive
  }*/
  // Register the IRQ and i/o port addresses
  //DEV_register_irq(BX_NE2K_THIS s.base_irq, "NE2000 ethernet NIC");

   //DEV_register_ioread_handler(this, read_handler, addr, "ne2000 NIC", 3);
   //DEV_register_iowrite_handler(this, write_handler, addr, "ne2000 NIC", 3);


  BX_INFO("port 0x%x/32 irq %d mac %02x:%02x:%02x:%02x:%02x:%02x",
           (unsigned int)(BX_NE2K_THIS s.base_address),
           (int)(BX_NE2K_THIS s.base_irq),
           BX_NE2K_THIS s.physaddr[0],
           BX_NE2K_THIS s.physaddr[1],
           BX_NE2K_THIS s.physaddr[2],
           BX_NE2K_THIS s.physaddr[3],
           BX_NE2K_THIS s.physaddr[4],
           BX_NE2K_THIS s.physaddr[5]);

  // Initialise the mac address area by doubling the physical address
  BX_NE2K_THIS s.macaddr[0]  = BX_NE2K_THIS s.physaddr[0];
  BX_NE2K_THIS s.macaddr[1]  = BX_NE2K_THIS s.physaddr[0];
  BX_NE2K_THIS s.macaddr[2]  = BX_NE2K_THIS s.physaddr[1];
  BX_NE2K_THIS s.macaddr[3]  = BX_NE2K_THIS s.physaddr[1];
  BX_NE2K_THIS s.macaddr[4]  = BX_NE2K_THIS s.physaddr[2];
  BX_NE2K_THIS s.macaddr[5]  = BX_NE2K_THIS s.physaddr[2];
  BX_NE2K_THIS s.macaddr[6]  = BX_NE2K_THIS s.physaddr[3];
  BX_NE2K_THIS s.macaddr[7]  = BX_NE2K_THIS s.physaddr[3];
  BX_NE2K_THIS s.macaddr[8]  = BX_NE2K_THIS s.physaddr[4];
  BX_NE2K_THIS s.macaddr[9]  = BX_NE2K_THIS s.physaddr[4];
  BX_NE2K_THIS s.macaddr[10] = BX_NE2K_THIS s.physaddr[5];
  BX_NE2K_THIS s.macaddr[11] = BX_NE2K_THIS s.physaddr[5];
    
  // ne2k signature
  for (Bitu i = 12; i < 32; i++) 
    BX_NE2K_THIS s.macaddr[i] = 0x57;
    
  // Bring the register state into power-up state
  reset(BX_RESET_HARDWARE);
}

static void NE2000_TX_Event(Bitu val) {
    (void)val;//UNUSED
	theNE2kDevice->tx_timer();
}

/* Tell the other end whether the guest uses the card, and write changes of the link to the log file */
static void NE2000_UpdateLink(void) {
	static unsigned int stopped = 1000; /* ms */
	static bool lastlink = true;
	const bx_ne2k_t &s = theNE2kDevice->s;
	bool use = theNE2kDevice->running() && !(s.rtl_config3 & RTL_CONFIG3_PWRDN);

#if !defined(OSFREE)
# if C_IPX
	if (IPX_WantsEthernet()) use = true;
# endif
	if (DOSNET_IsActive() && !(s.rtl_config3 & RTL_CONFIG3_PWRDN)) use = true;
#endif

	/* drivers stop the card for a moment, for example if the receive buffer is full. That is not the end of the link. */
	if (use) stopped = 0;
	else if (stopped < 1000) stopped++;
	ethernet->SetLinkUp(stopped < 1000);

	const bool link = NE2K_LinkUp();
	if (link != lastlink) LOG_MSG("NE2000: Ethernet link is %s",link?"up":"down");
	lastlink = link;
}

static void NE2000_Poller(void) {
	NE2000_UpdateLink();
	ethernet->GetPackets([](const uint8_t* packet, int len) {
		//LOG_MSG("NE2000: Received %d bytes", header->len);

#if !defined(OSFREE)
# if C_IPX
		// The IPX emulation of the DOSBox-X DOS kernel listens too. It does not need a driver
		// for the card, so this comes before the checks of the state of the card.
		if (ethernet->IsTunnelConnected()) {
			const unsigned char *ipx = NULL;
			unsigned int ipxlen = 0,vari = 0;

			if (len > 0 && is_IPX_ethernet_frame(packet,(unsigned int)len,&ipx,&ipxlen,&vari) &&
				IPX_WantsEthernet() && NE2K_IPXPeerPacket(packet,ipx,ipxlen,vari))
				IPX_IncomingEthernet(packet,ipx,ipxlen);
		}
# endif
		// so do the network drivers of the DOSBox-X DOS kernel
		if (len > 0 && !(theNE2kDevice->s.rtl_config3 & RTL_CONFIG3_PWRDN))
			DOSNET_Receive(packet,(unsigned int)len);
#endif

		// don't receive in loopback modes
		if((theNE2kDevice->s.DCR.loop == 0) || (theNE2kDevice->s.TCR.loop_cntl != 0))
			return;

#if !defined(OSFREE)
# if C_IPX
		// If NE2000 IPX redirection is enabled, block incoming IPX packets
		if (ne2k_ipx_redirect && is_IPX_ethernet_frame(packet,len,NULL,NULL,NULL))
			return;
# endif
#endif

		if (theNE2kDevice->s.rtl_config3 & RTL_CONFIG3_PWRDN) return;

		theNE2kDevice->rx_frame(packet, len);
	});
}

#if !defined(OSFREE)
# if C_IPX
void NE2K_IncomingIPX(const unsigned char *buf,unsigned int len) {
	if (buf == NULL || len < 30) return;
	if (theNE2kDevice == NULL) return;
	if (len >= 1536) return;

	/* Use the IPX_OLD_LLC variant preferred by Windows 95 */
	unsigned char *tmp = new unsigned char[len + 17];

	memcpy(tmp,buf+10,6); // destination MAC address
	memcpy(tmp+6,buf+22,6); // source MAC address
	*((uint16_t*)(tmp+12)) = htobe16(len); // EtherType (as length)
	memcpy(tmp+14,"\xE0\xE0\x03",3); // LLC header
	memcpy(tmp+17,buf,len); // payload

	theNE2kDevice->rx_frame(tmp, len + 17);

	delete[] tmp;
}
# endif
#endif

#if !defined(OSFREE)
# if C_IPX
/* True if IPX packets of the DOSBox-X DOS kernel can go over the Ethernet emulation: the card is enabled and
 * connected to another DOSBox-X with ETHNET. Returns the MAC address, which is the IPX node address. */
bool NE2K_IPXTunnelReady(unsigned char *mac) {
	return ethernet != NULL && ethernet->IsTunnelConnected() && NE2K_GetMacAddress(mac);
}

/* Frame types that the other machines use for IPX. A driver only sees the frame type that it is set to, so each
 * machine gets the one that it sends itself. */
struct IPXEthernetPeer {
	unsigned char	mac[6];
	unsigned int	vari;		// frame type of the last packet
	std::string	broadcast;	// last broadcast, to recognize its copies
	unsigned int	broadcast_vari;
	double		broadcast_time;
};

static std::list<IPXEthernetPeer> ipx_ethernet_peers; // the machine heard last is first

/* An IPX packet for the DOSBox-X DOS kernel arrived. Returns false if it is another copy of a broadcast. */
static bool NE2K_IPXPeerPacket(const unsigned char *frame,const unsigned char *ipx,unsigned int ipxlen,unsigned int vari) {
	const unsigned int max_peers = 64;
	std::list<IPXEthernetPeer>::iterator i = ipx_ethernet_peers.begin();

	while (i != ipx_ethernet_peers.end() && memcmp(i->mac,frame+6,6) != 0) ++i;
	if (i == ipx_ethernet_peers.end()) {
		IPXEthernetPeer n;

		memcpy(n.mac,frame+6,6);
		n.broadcast_vari = IPX_NONE;
		n.broadcast_time = 0;
		if (ipx_ethernet_peers.size() >= max_peers) ipx_ethernet_peers.pop_back();
		ipx_ethernet_peers.push_front(n);
	}
	else {
		ipx_ethernet_peers.splice(ipx_ethernet_peers.begin(),ipx_ethernet_peers,i);
	}

	IPXEthernetPeer &peer = ipx_ethernet_peers.front();

	if (memcmp(frame,"\xFF\xFF\xFF\xFF\xFF\xFF",6) != 0) {
		peer.vari = vari;
		return true;
	}

	/* DOSBox-X sends a broadcast once for each frame type in use (see NE2K_SendIPX). The program must see it once.
	 * If the program sends the same data again, that begins with the same frame type again. */
	const double now = PIC_FullIndex();

	if (peer.broadcast_vari != IPX_NONE && peer.broadcast_vari != vari && (now - peer.broadcast_time) < 1000.0 &&
		peer.broadcast.size() == ipxlen && memcmp(peer.broadcast.data(),ipx,ipxlen) == 0) return false;

	peer.vari = vari;
	peer.broadcast.assign((const char*)ipx,ipxlen);
	peer.broadcast_vari = vari;
	peer.broadcast_time = now;
	return true;
}

static void NE2K_SendIPXFrame(const unsigned char *destmac,const unsigned char *buf,unsigned int len,unsigned int vari) {
	unsigned char tmp[1514 + 1];
	unsigned int hdrlen = 14;

	if (len < 30 || len + 17u > 1514u || !NE2K_IPXTunnelReady(tmp+6/*source MAC address*/)) return;

	memcpy(tmp,destmac,6); // destination MAC address
	switch (vari) {
		case IPX_8137:
			*((uint16_t*)(tmp+12)) = htobe16(0x8137); // EtherType
			break;
		case IPX_OLD:
			*((uint16_t*)(tmp+12)) = htobe16((uint16_t)((len + 1u) & ~1u)); // length, always even as NetWare does it
			break;
		default: /* IPX_OLD_LLC */
			*((uint16_t*)(tmp+12)) = htobe16((uint16_t)(len + 3u)); // length, LLC header included
			memcpy(tmp+14,"\xE0\xE0\x03",3); // LLC header
			hdrlen = 17;
			break;
	}
	memcpy(tmp+hdrlen,buf,len); // payload

	/* IPX has no checksum. This also tells a raw 802.3 frame from the others, and not all programs fill it in. */
	tmp[hdrlen] = tmp[hdrlen+1] = 0xFF;

	unsigned int framelen = hdrlen + len;

	if (vari != IPX_OLD_LLC && (len & 1u)) tmp[framelen++] = 0;

	/* smallest Ethernet frame */
	if (framelen < 60) {
		memset(tmp+framelen,0,60-framelen);
		framelen = 60;
	}

	if (CaptureState & CAPTURE_NETWORK) Capture_WritePacket(true/*send*/,tmp,framelen);
	ethernet->SendPacket(tmp,(int)framelen);
}

/* Send an IPX packet of the DOSBox-X DOS kernel. The card itself does not take part.
 * default_vari is the frame type for machines that have not sent anything yet. */
void NE2K_SendIPX(const unsigned char *destmac,const unsigned char *buf,unsigned int len,unsigned int default_vari) {
	if (memcmp(destmac,"\xFF\xFF\xFF\xFF\xFF\xFF",6) == 0) {
		/* once for each frame type that somebody uses */
		bool used[IPX_8137+1] = {false};

		NE2K_SendIPXFrame(destmac,buf,len,default_vari);
		used[default_vari] = true;
		for (const auto &peer : ipx_ethernet_peers) {
			if (!used[peer.vari]) {
				used[peer.vari] = true;
				NE2K_SendIPXFrame(destmac,buf,len,peer.vari);
			}
		}
		return;
	}

	for (const auto &peer : ipx_ethernet_peers) {
		if (memcmp(peer.mac,destmac,6) == 0) {
			default_vari = peer.vari;
			break;
		}
	}
	NE2K_SendIPXFrame(destmac,buf,len,default_vari);
}
# endif
#endif

uint32_t NE2K_GetSpeed(void) {
	const uint32_t speed = ethernet != NULL ? ethernet->GetLinkSpeed() : 0;
	return (speed == 0 || speed > 10000000u) ? 10000000u : speed;
}

#if !defined(OSFREE)
/* For the network drivers of the DOSBox-X DOS kernel, which use the connection without the registers of the card */
bool NE2K_SendPacket(const unsigned char *buf,unsigned int len) {
	if (theNE2kDevice == NULL || ethernet == NULL || !NE2K_LinkUp()) return false;
	if (CaptureState & CAPTURE_NETWORK) Capture_WritePacket(true/*send*/,buf,len);
	ethernet->SendPacket(buf,(int)len);
	return true;
}
#endif

extern std::string niclist;

/* PC-98: the card is a Melco (Buffalo) LGY-98 on the C-bus, a DP8390 with these ports, relative to the base address:
 *   000h-00Fh  registers of the DP8390
 *   018h       reset (read), as Melco's drivers do it
 *   200h       data port
 *   300h       reset (read), as the drivers of Linux and BSD do it
 *   30Ah-30Ch  00h 40h 26h, the vendor part of Melco's Ethernet addresses
 *   30Dh       serial EEPROM: bit 3 clock, bit 2 chip select, bit 1 data in, bit 0 data out
 * It has no jumpers. Melco's LGYSETUP.EXE stores the settings in the EEPROM.
 *
 * There is no public documentation. Sources: the LGY-98 emulation of NP2kai (sequences seen on a real card), the one of
 * MAME, and the ne2k_cbus driver of the Linux PC-9800 patches. Where the EEPROM has the base address is not known. */
#define LGY98_EE_INT 6u /* EEPROM word: bit n is set for INT n of the C-bus */

static const uint8_t lgy98_int_irq[7] = { 3, 5, 6, 9, 10, 12, 13 }; /* INT 0-6 of the C-bus */

class LGY98_EEPROM { /* 93C46, 64 words of 16 bits */
public:
	uint16_t data[64];

	/* words other than LGY98_EE_INT as NP2kai has them */
	void Init(unsigned int irq) {
		for (unsigned int i=0;i < 64;i++) data[i] = (i >= 9 && i < 56) ? 0xFFFF : 0x0000;
		for (unsigned int i=0;i < 7;i++) {
			if (lgy98_int_irq[i] == irq) data[LGY98_EE_INT] = (uint16_t)(1u << i);
		}
	}
	/* returns 0 if the word is not valid */
	unsigned int IRQ(void) const {
		for (unsigned int i=0;i < 7;i++) {
			if (data[LGY98_EE_INT] == (1u << i)) return lgy98_int_irq[i];
		}
		return 0;
	}
	/* power on, the contents stay */
	void Reset(void) {
		pins = 0;
		out = true;
		write_enable = false;
		Deselect();
	}
	uint8_t Read(void) const {
		return (uint8_t)(pins | (out ? 0x01u : 0x00u)); /* bit 0: data out */
	}
	void Write(uint8_t val) {
		const uint8_t old = pins;

		pins = val & (CLK|CS|DI);
		if (!(pins & CS)) {
			if (old & CS) Program();
			Deselect();
		}
		else if ((pins & CLK) && !(old & CLK)) {
			Clock((pins & DI) != 0);
		}
	}
private:
	enum : uint8_t { DI=0x02, CS=0x04, CLK=0x08 };

	uint8_t pins = 0;
	bool out = true;
	bool write_enable = false;
	bool started = false;
	unsigned int bits = 0;		/* received after the start bit */
	uint32_t shift = 0;		/* opcode (2), address (6), data (16) */
	uint16_t rdata = 0;

	unsigned int Opcode(void) const { return (shift >> 22u) & 3u; }
	unsigned int Address(void) const { return (shift >> 16u) & 0x3Fu; }

	void Deselect(void) {
		started = false;
		bits = 0;
		shift = 0;
		out = true; /* not driven, or ready */
	}
	void Clock(bool di) {
		if (!started) {
			started = di;
			return;
		}
		if (bits >= 8 && Opcode() == 2) { /* read, runs on into the next word */
			const unsigned int n = bits - 8u;
			if ((n & 15u) == 0) rdata = data[(Address() + (n >> 4u)) & 0x3Fu];
			out = (rdata >> (15u - (n & 15u))) & 1u;
			bits++;
			return;
		}
		if (bits < 24) {
			if (di) shift |= 1u << (23u - bits);
			bits++;
			if (bits == 8 && Opcode() == 2) out = false; /* dummy bit */
		}
	}
	/* the chip programs after chip select has gone low */
	void Program(void) {
		if (!started || bits < 8) return;

		const uint16_t val = (uint16_t)shift;
		const unsigned int a = Address();

		switch (Opcode()) {
			case 0:
				if ((a >> 4u) == 3) write_enable = true;
				else if ((a >> 4u) == 0) write_enable = false;
				else if (write_enable && ((a >> 4u) == 2 || bits == 24)) { /* erase or write all */
					for (uint16_t &w : data) w = ((a >> 4u) == 2) ? 0xFFFF : val;
				}
				break;
			case 1:
				if (write_enable && bits == 24) data[a] = val;
				break;
			case 3:
				if (write_enable) data[a] = 0xFFFF;
				break;
			default:
				break;
		}
	}
};

static LGY98_EEPROM lgy98_eeprom;

static Bitu lgy98_read(Bitu port,Bitu len) {
	const Bitu ofs = port - theNE2kDevice->s.base_address;

	if (ofs == 0x200) return theNE2kDevice->asic_read(0x00,(unsigned int)len);

	/* everything else is 8 bits wide, the bus splits larger accesses */
	if (len > 1) return lgy98_read(port,1) | (IO_ReadB(port+1) << 8u);

	if (ofs < 0x10) return theNE2kDevice->read((uint32_t)port,1) & 0xFFu;

	switch (ofs) {
		case 0x018:
		case 0x300:
			theNE2kDevice->reset(BX_RESET_SOFTWARE);
			return 0x00;
		case 0x30A: return 0x00;
		case 0x30B: return 0x40;
		case 0x30C: return 0x26;
		case 0x30D: return lgy98_eeprom.Read();
		default: break;
	}
	return 0xFF;
}

static void lgy98_write(Bitu port,Bitu val,Bitu len) {
	const Bitu ofs = port - theNE2kDevice->s.base_address;

	if (ofs == 0x200) {
		theNE2kDevice->asic_write(0x00,(uint32_t)val,(unsigned int)len);
	}
	else if (len > 1) {
		lgy98_write(port,val & 0xFFu,1);
		IO_WriteB(port+1,(uint8_t)(val >> 8u));
	}
	else if (ofs < 0x10) {
		theNE2kDevice->write((uint32_t)port,(uint32_t)val & 0xFFu,1);
	}
	else if (ofs == 0x30D) {
		lgy98_eeprom.Write((uint8_t)val);
	}
}

extern bool ISAPNPPORT;

class NE2K: public Module_base {
public:
	Bitu base = 0,irq = 0; // settings, as a BIOS or the jumpers assign it

	/* card type=ne2000 with ISA Plug & Play: I/O base addresses offered to the guest are the multiples of 20h
	 * in this range that no other emulated device uses. The guest cannot be relied on to avoid these by itself,
	 * it may not have detected the non-PnP ones yet, especially during installation of Windows. */
	static constexpr Bitu pnp_io_min = 0x220;
	static constexpr Bitu pnp_io_max = 0x380;

	bool PnPBaseAllowed(Bitu port) const {
		if (port == base) return true;
		if (port < pnp_io_min || port > pnp_io_max || (port & 0x1F) != 0) return false;
		return ((pnp_io_free >> ((port - pnp_io_min) >> 5u)) & 1u) != 0;
	}

	/* Move the card. The guest can do it with ISA Plug & Play and with the PCI base address register. */
	void Configure(Bitu newbase,Bitu newirq,bool active,bool map_only=false) {
		bx_ne2k_t &s = theNE2kDevice->s;
		const bool map = (active || map_only) && newbase != 0;

		if (s.base_irq != (int)newirq || !active) theNE2kDevice->lower_irq();
		s.base_irq = (int)newirq;
		s.active = active;

		if (mapped && (!map || newbase != s.base_address)) {
			for (Bitu i = 0; i < 0x20; i++) {
				ReadHandler8[i].Uninstall();
				WriteHandler8[i].Uninstall();
			}
			mapped = false;
		}
		s.base_address = (uint32_t)newbase;
		if (map && !mapped) {
			for (Bitu i = 0; i < 0x20; i++) {
				ReadHandler8[i].Install(newbase+i,dosbox_read,IO_MB|IO_MW);
				WriteHandler8[i].Install(newbase+i,dosbox_write,IO_MB|IO_MW);
			}
			mapped = true;
		}
	}

	void ConfigureLGY98(void) {
		bx_ne2k_t &s = theNE2kDevice->s;
		static const uint16_t ports[] = { 0x018, 0x200, 0x300, 0x30A, 0x30B, 0x30C, 0x30D };

		theNE2kDevice->lower_irq();
		s.base_irq = (int)irq;
		s.base_address = (uint32_t)base;
		s.active = true;
		if (mapped) return;

		for (Bitu i = 0; i < 0x10; i++) {
			ReadHandler8[i].Install(base+i,lgy98_read,IO_MB|IO_MW);
			WriteHandler8[i].Install(base+i,lgy98_write,IO_MB|IO_MW);
		}
		for (Bitu i = 0; i < sizeof(ports)/sizeof(ports[0]); i++) {
			ReadHandler8[0x10+i].Install(base+ports[i],lgy98_read,IO_MB|IO_MW);
			WriteHandler8[0x10+i].Install(base+ports[i],lgy98_write,IO_MB|IO_MW);
		}
		mapped = true;
	}

private:
	bool mapped = false;
	uint32_t pnp_io_free = 0; // bit N: pnp_io_min + (N * 20h) is not used by another device

	void FindFreeIO(void) {
		pnp_io_free = 0;
		for (Bitu port = pnp_io_min; port <= pnp_io_max; port += 0x20) {
			if (port == 0x260) continue; // has the ISA PnP address port 279h
			if (IO_IsRangeUnclaimed(port,0x20)) pnp_io_free |= 1u << ((port - pnp_io_min) >> 5u);
		}
	}

	// Data
	IO_ReadHandleObject ReadHandler8[0x20];
	IO_WriteHandleObject WriteHandler8[0x20];
	IO_ReadHandleObject ReadHandler16[0x10];
	IO_WriteHandleObject WriteHandler16[0x10];

public:
	bool load_success;
	NE2K(Section* configuration):Module_base(configuration) {
		Section_prop * section=static_cast<Section_prop *>(configuration);

		load_success = true;
		// enabled?

		if(!section->Get_bool("ne2000")) {
			addne2k = false;
			load_success = false;
			return;
		}

		const char* backendstring = section->Get_string("backend");
		ethernet = OpenEthernetConnection(backendstring);
		if(!ethernet)
		{
			LOG_MSG("NE2000: Failed to open Ethernet backend %s", backendstring);
			addne2k = false;
			load_success = false;
			return;
		}

		const bool lgy98 = IS_PC98_ARCH;
		const std::string cardtype = lgy98 ? "lgy-98" : section->Get_string("card type");
		const bool pci = cardtype == "rtl8029as";

		if (pci && !has_pcibus_enable()) {
			LOG_MSG("NE2000: Card type %s needs the PCI bus ([dosbox] enable pci bus=true)",cardtype.c_str());
			addne2k = false;
			load_success = false;
			return;
		}

		// get irq and base
		irq = (Bitu)section->Get_int("nicirq");
		if(!(irq==3 || irq==4  || irq==5  || irq==6 ||irq==7 ||
			irq==9 || irq==10 || irq==11 || irq==12 ||irq==14 ||irq==15)) {
			irq=3;
		}
		base = (Bitu)section->Get_hex("nicbase");
		if(lgy98) {
			if(!(irq==3 || irq==5 || irq==12)) irq=3;
			if((base & 0x8FFF) != 0x00D0) base=0x10D0;
		}
		else if(pci && base>=0x200 && base<=0xFFE0) base &= ~(Bitu)0x1F;
		else if(!(base==0x260||base==0x280||base==0x300||base==0x320||base==0x340||base==0x380)) {
			base=0x300;
		}

        LOG_MSG("NE2000: Base=0x%x irq=%u card type=%s",(unsigned int)base,(unsigned int)irq,cardtype.c_str());

		// mac address
		const char* macstring=section->Get_string("macaddr");
		unsigned int macint[6];
		uint8_t mac[6];
		if(!strcmp(macstring,"random")) {
			mac[0]=((unsigned char)rand() & 0xFE) | 0x02; // unicast local admin
			mac[1]= (unsigned char)rand();
			mac[2]= (unsigned char)rand();
			mac[3]= (unsigned char)rand();
			mac[4]= (unsigned char)rand();
			mac[5]= (unsigned char)rand();
		}
		else if(sscanf(macstring,"%02x:%02x:%02x:%02x:%02x:%02x",
			&macint[0],&macint[1],&macint[2],&macint[3],&macint[4],&macint[5]) != 6) {
			mac[0]=0xac;mac[1]=0xde;mac[2]=0x48;
			mac[3]=0x88;mac[4]=0xbb;mac[5]=0xaa;
		} else {
			mac[0]=macint[0]; mac[1]=macint[1];
			mac[2]=macint[2]; mac[3]=macint[3];
			mac[4]=macint[4]; mac[5]=macint[5];
		}

		// create the bochs NIC class
		theNE2kDevice = new bx_ne2k_c ();
		memcpy(theNE2kDevice->s.physaddr, mac, 6);

		theNE2kDevice->s.base_address=(uint32_t)base;
		theNE2kDevice->s.base_irq=(int)irq;

		theNE2kDevice->s.rtl8019as = !lgy98 && cardtype != "ne2000";
		theNE2kDevice->s.rtl8029as = pci;
		theNE2kDevice->s.pnp = cardtype == "rtl8019aspnp";
		if (cardtype == "ne2000" && ISAPNPPORT && section->Get_bool("isapnp")) {
			if (base == 0x260)
				LOG_MSG("NE2000: No ISA Plug & Play with nicbase=260, it overlaps the ISA PnP address port 279h");
			else
				theNE2kDevice->s.pnp = true;
		}
		theNE2kDevice->s.active = true;
		theNE2kDevice->s.rtl_eecr = 0;
		theNE2kDevice->s.rtl_config2 = RTL_CONFIG2_BSELB;
		theNE2kDevice->s.rtl_config3 = RTL_CONFIG3_LEDS0;

		theNE2kDevice->init();

		// install I/O-handlers and timer
		if (lgy98) {
			lgy98_eeprom.Init((unsigned int)irq);
			lgy98_eeprom.Reset();
			ConfigureLGY98();
		}
		else {
			FindFreeIO(); // before the card itself takes any
			Configure(base,irq,true);
		}
		TIMER_AddTickHandler(NE2000_Poller);
		addne2k = true;
	}
	
	~NE2K() {
		if (ethernet) delete ethernet;
		ethernet = nullptr;
		if (theNE2kDevice) {
			theNE2kDevice->lower_irq(); // it may share the line with another device
			delete theNE2kDevice;
		}
		theNE2kDevice = nullptr;
		TIMER_DelTickHandler(NE2000_Poller);
		PIC_RemoveEvents(NE2000_TX_Event);
		if (addne2k) VFILE_Remove("NE2000.COM","SYSTEM");
	}
};

static NE2K* test = NULL;

/* card type=rtl8019aspnp: the ISA Plug & Play registers of the RTL8019AS. It has one logical device. The I/O port and
 * IRQ choices are those the chip can do (CONFIG1); the resource data comes from the EEPROM of a card, this is not
 * a copy of a real one.
 *
 * card type=ne2000 with isapnp=true: the same registers and IDs, so that Windows 95/98/ME use their own NE2000 driver.
 * The original NE2000 is not a Plug & Play card. It prefers the configured resources, and only moves if the guest
 * wants it to, to a base address that no other emulated device uses. */
class NE2K_PnP : public ISAPnPDevice {
public:
	uint8_t act = 0;	/* 30h activate */
	uint8_t rchk = 0;	/* 31h I/O range check */
	uint16_t io = 0;	/* 60h-61h */
	uint8_t irqsel = 0;	/* 70h */

	/* IRQs of the RTL8019AS. The second group is normally used by COM ports, sound cards, PS/2 mouse and IDE. */
	static constexpr uint16_t irqs_first = (1u << 9) | (1u << 10) | (1u << 11);
	static constexpr uint16_t irqs_last = (1u << 3) | (1u << 4) | (1u << 5) | (1u << 12) | (1u << 15);

	NE2K_PnP() : ISAPnPDevice() {
		resource_ident = 0;
		host_writed(ident+0,ISAPNP_ID('R','T','L',0x8,0x0,0x1,0x9)); /* RTL8019 */
		host_writed(ident+4,0xFFFFFFFFUL);
		checksum_ident();

		const bool rtl = theNE2kDevice->s.rtl8019as;

		alloc((rtl ? 256 : 512) - 9/*ident*/);
		begin_write_res();
		write_ISAPnP_version(/*version*/1,0,/*vendor*/0x10);
		write_Identifier_String(rtl ? "REALTEK PLUG & PLAY ETHERNET CARD" : "NE2000 PLUG & PLAY ETHERNET CARD");
		write_Logical_Device_ID('R','T','L',0x8,0x0,0x1,0x9); // RTL8019
		write_Compatible_Device_ID('P','N','P',0x8,0x0,0xD,0x6); // PNP80D6: NE2000 compatible
		if (rtl) {
			write_IRQ_Format(ISAPnPDevice::irq2mask(3,4,5,9) | ISAPnPDevice::irq2mask(10,11,12,15));
			write_IO_Port(/*min*/0x220,/*max*/0x3E0,/*count*/0x20,/*align*/0x20);
		}
		else {
			/* the settings come first. If only the IRQ is a problem, keep the I/O base */
			write_choice(PreferredDependentConfiguration,irq2mask((int)test->irq),test->base,test->base);
			write_choice(AcceptableDependentConfiguration,irqs_first,test->base,test->base);
			write_choices(AcceptableDependentConfiguration,irqs_first);
			write_choices(SubOptimalDependentConfiguration,irqs_last);
			write_End_Dependent_Functions();
		}
		end_write_res();        // END
	}
	void write_choice(const DependentFunctionConfig cfg,const uint16_t irqs,const Bitu io_min,const Bitu io_max) {
		write_Dependent_Function_Start(cfg,true);
		write_IO_Port((uint16_t)io_min,(uint16_t)io_max,/*count*/0x20,/*align*/0x20);
		write_IRQ_Format(irqs);
	}
	/* one choice for each run of consecutive I/O base addresses that can be used */
	void write_choices(const DependentFunctionConfig cfg,const uint16_t irqs) {
		for (Bitu port = NE2K::pnp_io_min; port <= NE2K::pnp_io_max; port += 0x20) {
			if (!test->PnPBaseAllowed(port)) continue;
			const Bitu first = port;
			while (port + 0x20 <= NE2K::pnp_io_max && test->PnPBaseAllowed(port + 0x20)) port += 0x20;
			write_choice(cfg,irqs,first,port);
		}
	}
	~NE2K_PnP();
	/* as a PnP BIOS leaves the card: active at the configured resources */
	void BIOSConfigure() {
		io = (uint16_t)test->base;
		irqsel = (uint8_t)test->irq;
		act = 1;
		rchk = 0;
		Apply();
	}
	void Apply() {
		if (test == NULL || theNE2kDevice == NULL) return;
		uint8_t irq = (irqsel == 2) ? 9 : irqsel;
		uint16_t port = io;
		if (!theNE2kDevice->s.rtl8019as) { /* only what the resource data offers, do not take the ports of other devices */
			if (!test->PnPBaseAllowed(port)) port = 0;
			if (irq != test->irq && !(((irqs_first | irqs_last) >> irq) & 1)) irq = 0;
		}
		test->Configure(port,irq,act != 0,/*range check*/(rchk & 2) != 0);
		LOG(LOG_MISC,LOG_DEBUG)("NE2000 PnP: %s, I/O %03Xh, IRQ %u",act?"active":"inactive",(unsigned)port,(unsigned)irq);
	}
	void config(Bitu val) override {
		if (val & 1) { /* reset the logical device */
			if (theNE2kDevice && !theNE2kDevice->s.rtl8019as) {
				BIOSConfigure(); /* back to the settings */
			}
			else {
				act = rchk = irqsel = 0;
				io = 0;
				Apply();
			}
			if (theNE2kDevice) theNE2kDevice->reset(BX_RESET_HARDWARE);
		}
	}
	void select_logical_device(Bitu val) override {
		logical_device = (unsigned char)val;
	}
	uint8_t read(Bitu addr) override {
		if (logical_device != 0) return 0x00;
		switch (addr) {
			case 0x30: return act;
			case 0x31: return rchk;
			case 0x60: return (uint8_t)(io >> 8);
			case 0x61: return (uint8_t)io;
			case 0x70: return irqsel;
			case 0x71: return 0x02; /* edge, high */
			case 0x74: case 0x75: return 0x04; /* no DMA */
			default: return 0x00;
		}
	}
	void write(Bitu addr,Bitu val) override {
		if (logical_device != 0) return;
		switch (addr) {
			case 0x30:
				act = val & 1;
				Apply();
				LOG_MSG("NE2000: ISA PnP %s card, Base=0x%x irq=%u",act?"activated":"deactivated",
					(unsigned int)theNE2kDevice->s.base_address,(unsigned int)theNE2kDevice->s.base_irq);
				return;
			case 0x31: rchk = val & 3; break;
			case 0x60: io = (uint16_t)((io & 0xFF) | ((val & 3) << 8)); return; /* takes effect with the low byte */
			case 0x61: io = (uint16_t)((io & 0x300) | (val & 0xE0)); break;
			case 0x70: irqsel = val & 0xF; break;
			default: return;
		}
		Apply();
	}
};

/* card type=rtl8029as: the PCI configuration space of the RTL8029AS (datasheet LS009.0) */
class PCI_RTL8029_Device : public PCI_Device {
public:
	PCI_RTL8029_Device() : PCI_Device(0x10EC,0x8029) {
		host_writew(config+0x06,0x0200);	/* DEVSEL timing 01b */
		config[0x08] = 0x00;			/* revision */
		config[0x09] = 0x00;			/* class 020000h: Ethernet controller */
		config[0x0A] = 0x00;
		config[0x0B] = 0x02;
		config[0x0E] = 0x00;			/* header type */
		config_writemask[0x04] = 0x03;		/* I/O and memory (boot ROM, not emulated) enable */
		host_writed(config_writemask+0x10,0xFFFFFFE0u); /* BAR0: 32 bytes of I/O space */
		host_writew(config+0x2C,0x10EC);	/* subsystem vendor */
		host_writew(config+0x2E,0x8029);	/* subsystem */
		config_writemask[0x3C] = 0x0F;
		config[0x3D] = 0x01;			/* INTA# */
	}
	~PCI_RTL8029_Device();
	/* as a BIOS leaves it */
	void BIOSConfigure() {
		host_writew(config+0x04,0x0001);	/* I/O space enabled */
		host_writed(config+0x10,(uint32_t)test->base | 0x01u);
		config[0x3C] = (uint8_t)test->irq;	/* interrupt line, as the BIOS routed INTA# */
		Apply();
	}
	void Apply() {
		if (test == NULL || theNE2kDevice == NULL) return;
		const uint32_t bar = host_readd(config+0x10) & 0xFFFFFFE0u;
		test->Configure(bar <= 0xFFE0u ? bar : 0,test->irq,(config[0x04] & 1) != 0);
	}
	void config_write(uint8_t regnum,Bitu iolen,uint32_t value) override {
		if (iolen != 1) {
			PCI_Device::config_write(regnum,iolen,value); /* byte by byte */
			return;
		}
		const unsigned char old = config[regnum];
		PCI_Device::config_write(regnum,iolen,value);
		/* the base address takes effect with the last byte, not half written */
		if ((regnum == 0x04 && config[regnum] != old) || regnum == 0x13) Apply();
	}
	void config_loaded() override {
		Apply();
	}
};

/* the ISA PnP and PCI emulation own these */
static NE2K_PnP *ne2k_pnp = NULL;
static PCI_RTL8029_Device *ne2k_pci = NULL;

NE2K_PnP::~NE2K_PnP() {
	ne2k_pnp = NULL;
}

PCI_RTL8029_Device::~PCI_RTL8029_Device() {
	ne2k_pci = NULL;
}

bool NE2K_IsInit(void) {
	return (test != NULL) && (theNE2kDevice != NULL) && (ethernet != NULL);;
}

bool NE2K_GetHardwareAddress(unsigned char *buf) {
	if (theNE2kDevice == NULL) return false;
	memcpy(buf,theNE2kDevice->s.physaddr,6);
	return true;
}

/* the IRQ that the card uses, or the setting if the guest has deactivated the card */
unsigned int NE2K_GetIRQ(void) {
	if (test == NULL || theNE2kDevice == NULL) return 0;
	return theNE2kDevice->s.base_irq > 0 ? (unsigned int)theNE2kDevice->s.base_irq : (unsigned int)test->irq;
}

/* the I/O base that the card uses, or the setting if the guest has deactivated the card */
unsigned int NE2K_GetIOBase(void) {
	if (test == NULL || theNE2kDevice == NULL) return 0;
	return theNE2kDevice->s.base_address != 0 ? (unsigned int)theNE2kDevice->s.base_address : (unsigned int)test->base;
}

bool NE2K_GetMacAddress(unsigned char *buf) {
	if (test == NULL || theNE2kDevice == NULL || ethernet == NULL) return false;

#if !defined(OSFREE)
# if C_IPX
	// If the MAC address is the stock default, then don't use it, because the DOSBox-X scheme
	// will cause all clients to use the same MAC address and then IPX won't work.
	if (!memcmp(theNE2kDevice->s.physaddr,"\xAC\xDE\x48\x88\x99\xAA",6)) return false;
# endif
#endif

	memcpy(buf,theNE2kDevice->s.physaddr,6);
	return true;
}

void NE2K_ShutDown(Section* sec) {
    (void)sec;//UNUSED
	if (test) {
        delete test;	
        test = NULL;
    }
}

void NE2K_OnReset(Section* sec) {
    (void)sec;//UNUSED
	if (test == NULL) {
		LOG(LOG_MISC,LOG_DEBUG)("Allocating NE2000 emulation");
		test = new NE2K(control->GetSection("ne2000"));

		if (!test->load_success) {
			LOG(LOG_MISC,LOG_DEBUG)("Sorry, NE2000 allocation failed to load");
			delete test;
			test = NULL;
		}
		else if (theNE2kDevice->s.pnp) {
			ne2k_pnp = new NE2K_PnP();
			ISA_PNP_devreg(ne2k_pnp);
			ne2k_pnp->BIOSConfigure();
		}
		else if (theNE2kDevice->s.rtl8029as) {
			ne2k_pci = new PCI_RTL8029_Device();
			if (RegisterPCIDevice(ne2k_pci,0,13) < 0 && RegisterPCIDevice(ne2k_pci,-1,-1) < 0) {
				LOG_MSG("NE2000: No free PCI slot");
				delete ne2k_pci;
				delete test;
				test = NULL;
			}
			else {
				ne2k_pci->BIOSConfigure();
			}
		}
	}
	else if (test != NULL) {
		/* the guest may have moved it, or left it running */
		theNE2kDevice->reset(BX_RESET_HARDWARE);
		if (IS_PC98_ARCH) {
			/* the guest may have changed the settings in the EEPROM */
			lgy98_eeprom.Reset();
			if (lgy98_eeprom.IRQ() != 0) test->irq = lgy98_eeprom.IRQ();
			test->ConfigureLGY98();
		}
		if (ne2k_pnp) ne2k_pnp->BIOSConfigure();
		if (ne2k_pci) ne2k_pci->BIOSConfigure();
	}
}

void NE2K_Init() {
	LOG(LOG_MISC,LOG_DEBUG)("Initializing NE2000 network card emulation");

	AddExitFunction(AddExitFunctionFuncPair(NE2K_ShutDown),true);
	AddVMEventFunction(VM_EVENT_RESET,AddVMEventFunctionFuncPair(NE2K_OnReset));
}
