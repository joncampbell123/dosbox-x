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


#include <string.h>
#include <ctype.h>
#include <sstream>
#include <string>
#include <SDL_timer.h>

#include "dosbox.h"

#include "inout.h"
#include "logging.h"
#include "pic.h"
#include "setup.h"
#include "bios.h"					// SetComPorts(..)
#include "callback.h"				// CALLBACK_Idle
#include "control.h"
#include "timer.h"				// PIT_TICK_RATE

#include "serialport.h"
#include "serialmouse.h"
#include "directserial.h"
#include "serialdummy.h"
#include "softmodem.h"
#include "nullmodem.h"
#include "seriallog.h"
#include "serialfile.h"

#include "cpu.h"

#define LOG_SER(x) log_ser 

#if !defined(OSFREE)
bool device_COM::Read(uint8_t * data,uint16_t * size) {
	// DTR + RTS on
	sclass->Write_MCR(0x03);
	for (uint16_t i=0; i<*size; i++)
	{
		uint8_t status;
		if(!(sclass->Getchar(&data[i],&status,true,1000))) {
			*size=i;
			return true;
		}
	}
	return true;
}


bool device_COM::Write(const uint8_t * data,uint16_t * size) {
	// DTR + RTS on
	sclass->Write_MCR(0x03);
	for (uint16_t i=0; i<*size; i++)
	{
		if(!(sclass->Putchar(data[i],true,true,1000))) {
			*size=i;
			sclass->Write_MCR(0x01);
			return false;
		}
	}
	// RTS off
	sclass->Write_MCR(0x01);
	return true;
}

bool device_COM::Seek(uint32_t * pos,uint32_t type) {
    (void)type;//UNUSED
	*pos = 0;
	return true;
}

bool device_COM::Close() {
	return false;
}

uint16_t device_COM::GetInformation(void) {
	return DeviceInfoFlags::Device | DeviceInfoFlags::Binary;
}

device_COM::device_COM(class CSerial* sc) {
	sclass = sc;
	SetName(serial_comname[sclass->idnumber]);
}

device_COM::~device_COM() {
	/* clear reference to myself so that we're not deleted twice (once by DOS_DelDevice the other by CSerial) */
	if (sclass != NULL && sclass->mydosdevice == this)
		sclass->mydosdevice = NULL;
}
#endif

// COM1 - COM9 objects
CSerial * serialports[9] = {
    nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
    nullptr
};
uint16_t serial_baseaddr[9] = {0,0,0,0,0,0,0,0,0};
bool serialMouseEmulated = false;

static Bitu SERIAL_Read (Bitu port, Bitu iolen) {
    (void)iolen;//UNUSED
	Bitu i=10;
	Bitu retval;
	Bitu index = port & 0x7;
    if ((port&0xff8) == 0) return 0xff;
    for (int k=0; k<9; k++)
        if ((port&0xff8) == serial_baseaddr[k]) {
            i=k;
            break;
        }
    if (i==10) return 0xff;
	if (!serialports[i]) return 0xff;

	switch (index) {
		case RHR_OFFSET:
			retval = serialports[i]->Read_RHR();
			break;
		case IER_OFFSET:
			retval = serialports[i]->Read_IER();
			break;
		case ISR_OFFSET:
			retval = serialports[i]->Read_ISR();
			break;
		case LCR_OFFSET:
			retval = serialports[i]->Read_LCR();
			break;
		case MCR_OFFSET:
			retval = serialports[i]->Read_MCR();
			break;
		case LSR_OFFSET:
			retval = serialports[i]->Read_LSR();
			break;
		case MSR_OFFSET:
			retval = serialports[i]->Read_MSR();
			break;
		case SPR_OFFSET:
			retval = serialports[i]->Read_SPR();
			break;
	}

#if SERIAL_DEBUG
	const char* const dbgtext[]=
		{"RHR","IER","ISR","LCR","MCR","LSR","MSR","SPR","DLL","DLM"};
	if(serialports[i]->dbg_register) {
		if((index<2) && ((serialports[i]->LCR)&LCR_DIVISOR_Enable_MASK))
			index += 8;
		serialports[i]->log_ser(serialports[i]->dbg_register,
			"read  0x%2x from %s.",retval,dbgtext[index]);
	}
#endif
	return retval;	
}
static void SERIAL_Write (Bitu port, Bitu val, Bitu) {
	Bitu i=10;
	Bitu index = port & 0x7;
    if ((port&0xff8) == 0) return;
    for (int k=0; k<9; k++)
        if ((port&0xff8) == serial_baseaddr[k]) {
            i=k;
            break;
        }
    if (i==10) return;
	if (!serialports[i]) return;

#if SERIAL_DEBUG
		const char* const dbgtext[]={"THR","IER","FCR",
			"LCR","MCR","!LSR","MSR","SPR","DLL","DLM"};
		if(serialports[i]->dbg_register) {
			Bitu debugindex=index;
			if((index<2) && ((serialports[i]->LCR)&LCR_DIVISOR_Enable_MASK))
				debugindex += 8;
			serialports[i]->log_ser(serialports[i]->dbg_register,
				"write 0x%2x to %s.",val,dbgtext[debugindex]);
		}
#endif
	switch (index) {
		case THR_OFFSET:
			serialports[i]->Write_THR ((uint8_t)val);
			return;
		case IER_OFFSET:
			serialports[i]->Write_IER ((uint8_t)val);
			return;
		case FCR_OFFSET:
			serialports[i]->Write_FCR ((uint8_t)val);
			return;
		case LCR_OFFSET:
			serialports[i]->Write_LCR ((uint8_t)val);
			return;
		case MCR_OFFSET:
			serialports[i]->Write_MCR ((uint8_t)val);
			return;
		case MSR_OFFSET:
			serialports[i]->Write_MSR ((uint8_t)val);
			return;
		case SPR_OFFSET:
			serialports[i]->Write_SPR ((uint8_t)val);
			return;
		default:
			serialports[i]->Write_reserved ((uint8_t)val, port & 0x7);
	}
}
#if SERIAL_DEBUG
void CSerial::log_ser(bool active, char const* format,...) {
	if(active) {
		// copied from DEBUG_SHOWMSG
		char buf[512];
		buf[0]=0;
		sprintf(buf,"%12.3f [%7u] ",(double)PIC_FullIndex(), (unsigned int)SDL_GetTicks());
		va_list msg;
		va_start(msg,format);
		vsprintf(buf+strlen(buf),format,msg);
		va_end(msg);
		// Add newline if not present
		Bitu len=(Bitu)strlen(buf);
		if(buf[len-1]!='\n') strcat(buf,"\r\n");
		fputs(buf,debugfp);
	}
}
#endif

void CSerial::changeLineProperties() {
	// update the event wait time
	const auto divider = baud_divider ? baud_divider : 1;
	const auto baudrate = 115200.0 * baud_multiplier / divider;
	const auto bitlen = 1000.0 / baudrate;
	bytetime=bitlen*(float)(1+5+1);		// startbit + minimum length + stopbit
	bytetime+= bitlen*(float)(LCR&0x3); // databits
	if(LCR&0x4) bytetime+=bitlen;		// 2nd stopbit
	if(LCR&0x8) bytetime+=bitlen;		// parity

#if SERIAL_DEBUG
	const char* const dbgtext[]={"none","odd","none","even","none","mark","none","space"};
	log_ser(dbg_serialtraffic,"New COM parameters: baudrate %5.0f, parity %s, wordlen %d, stopbits %d",
		1.0/bitlen*1000.0f,dbgtext[(LCR&0x38)>>3],(LCR&0x3)+5,((LCR&0x4)>>2)+1);
#endif	
	updatePortConfig(baudrate, LCR);
}

static void Serial_EventHandler(Bitu val) {
	Bitu serclassid=val&0xf;
	if(serialports[serclassid])
		serialports[serclassid]->handleEvent((uint16_t)(val>>4));
}

void CSerial::setEvent(uint16_t type, float duration) {
    PIC_AddEvent(Serial_EventHandler,duration,(Bitu)(((unsigned int)type<<4u)|(unsigned int)idnumber));
}

void CSerial::removeEvent(uint16_t type) {
    // TODO
	PIC_RemoveSpecificEvents(Serial_EventHandler,(Bitu)(((unsigned int)type<<4u)|(unsigned int)idnumber));
}

void CSerial::handleEvent(uint16_t type) {
	switch(type) {
		case SERIAL_TX_LOOPBACK_EVENT: {

#if SERIAL_DEBUG
			log_ser(dbg_serialtraffic,loopback_data<0x10?
				"tx 0x%02x (%u) (loopback)":"tx 0x%02x (%c) (loopback)",
				loopback_data, loopback_data);
#endif
			receiveByte (loopback_data);
			ByteTransmitted ();
			break;
		}
		case SERIAL_THR_LOOPBACK_EVENT: {
			loopback_data=txfifo->probeByte();
			ByteTransmitting();
			setEvent(SERIAL_TX_LOOPBACK_EVENT,bytetime);	
			break;
		}
		case SERIAL_ERRMSG_EVENT: {
			LOG_MSG("Serial%d: Errors: "\
				"Framing %d, Parity %d, Overrun RX:%d (IF0:%d), TX:%d, Break %d",
				(int)COMNUMBER,
				(int)framingErrors,
				(int)parityErrors,
				(int)overrunErrors,
				(int)overrunIF0,
				(int)txOverrunErrors,
				(int)breakErrors);
			errormsg_pending=false;
			framingErrors=0;
			parityErrors=0;
			overrunErrors=0;
			txOverrunErrors=0;
			overrunIF0=0;
			breakErrors=0;
			break;					  
		}
		case SERIAL_RX_TIMEOUT_EVENT: {
			rise(TIMEOUT_PRIORITY);
			break;
		}
		default: handleUpperEvent(type);
	}
}

/*****************************************************************************/
/* Interrupt control routines                                               **/
/*****************************************************************************/
void CSerial::rise (uint8_t priority) {
#if SERIAL_DEBUG
	if(priority&TX_PRIORITY && !(waiting_interrupts&TX_PRIORITY))
		log_ser(dbg_interrupt,"tx interrupt on.");
	if(priority&RX_PRIORITY && !(waiting_interrupts&RX_PRIORITY))
		log_ser(dbg_interrupt,"rx interrupt on.");
	if(priority&MSR_PRIORITY && !(waiting_interrupts&MSR_PRIORITY))
		log_ser(dbg_interrupt,"msr interrupt on.");
	if(priority&TIMEOUT_PRIORITY && !(waiting_interrupts&TIMEOUT_PRIORITY))
		log_ser(dbg_interrupt,"fifo rx timeout interrupt on.");
#endif
	
	waiting_interrupts |= priority;
	ComputeInterrupts();
}

// clears the pending interrupt, triggers other waiting interrupt
void CSerial::clear (uint8_t priority) {
	
#if SERIAL_DEBUG
	if(priority&TX_PRIORITY && (waiting_interrupts&TX_PRIORITY))
		log_ser(dbg_interrupt,"tx interrupt off.");
	if(priority&RX_PRIORITY && (waiting_interrupts&RX_PRIORITY))
		log_ser(dbg_interrupt,"rx interrupt off.");
	if(priority&MSR_PRIORITY && (waiting_interrupts&MSR_PRIORITY))
		log_ser(dbg_interrupt,"msr interrupt off.");
	if(priority&ERROR_PRIORITY && (waiting_interrupts&ERROR_PRIORITY))
		log_ser(dbg_interrupt,"error interrupt off.");
#endif
	waiting_interrupts &= (~priority);
	ComputeInterrupts();
}

void CSerial::ComputeInterrupts () {

	Bitu val = IER & waiting_interrupts;

	if (val & ERROR_PRIORITY)			ISR = ISR_ERROR_VAL;
	else if (val & TIMEOUT_PRIORITY)	ISR = ISR_FIFOTIMEOUT_VAL;
	else if (val & RX_PRIORITY)			ISR = ISR_RX_VAL;
	else if (val & TX_PRIORITY)			ISR = ISR_TX_VAL;
	else if (val & MSR_PRIORITY)		ISR = ISR_MSR_VAL;
	else ISR = ISR_CLEAR_VAL;

	if(val && !irq_active) 
	{
		irq_active=true;
		if(op2) {
			PIC_ActivateIRQ(irq);
#if SERIAL_DEBUG
			log_ser(dbg_interrupt,"IRQ%d on.",irq);
#endif
		}
	} else if((!val) && irq_active) {
		irq_active=false;
		if(op2) { 
			PIC_DeActivateIRQ(irq);
#if SERIAL_DEBUG
			log_ser(dbg_interrupt,"IRQ%d off.",irq);
#endif
		}
	}
}

/*****************************************************************************/
/* Can a byte be received?                                                  **/
/*****************************************************************************/
bool CSerial::CanReceiveByte() {
	return !rxfifo->isFull();
}

/*****************************************************************************/
/* A byte was received                                                      **/
/*****************************************************************************/
void CSerial::receiveByteEx (uint8_t data, uint8_t error) {
#if SERIAL_DEBUG
	log_ser(dbg_serialtraffic,data<0x10 ? "\t\t\t\trx 0x%02x (%u)":
		"\t\t\t\trx 0x%02x (%c)", data, data);
#endif
	if (!(rxfifo->addb(data))) {
		// Overrun error ;o
		error |= LSR_OVERRUN_ERROR_MASK;
	}
	removeEvent(SERIAL_RX_TIMEOUT_EVENT);
	if(rxfifo->getUsage()==rx_interrupt_threshold) rise (RX_PRIORITY);
	else setEvent(SERIAL_RX_TIMEOUT_EVENT,bytetime*4.0f);

	if(error) {
		// A lot of UART chips generate a framing error too when receiving break
		if(error&LSR_RX_BREAK_MASK) error |= LSR_FRAMING_ERROR_MASK;
#if SERIAL_DEBUG
		log_ser(dbg_serialtraffic,"with error: framing=%d,overrun=%d,break=%d,parity=%d",
			(error&LSR_FRAMING_ERROR_MASK)>0,(error&LSR_OVERRUN_ERROR_MASK)>0,
			(error&LSR_RX_BREAK_MASK)>0,(error&LSR_PARITY_ERROR_MASK)>0);
#endif
		if(FCR&FCR_ACTIVATE) {
			// error and FIFO active
			if(!errorfifo->isFull()) {
				errors_in_fifo++;
				errorfifo->addb(error);
			}
			else {
				uint8_t toperror=errorfifo->getTop();
				if(!toperror) errors_in_fifo++;
				errorfifo->addb(error|toperror);
			}
			if(errorfifo->probeByte()) {
				// the next byte in the error fifo has an error
				rise (ERROR_PRIORITY);
				LSR |= error;
			}
		} else {
			// error and FIFO inactive
			rise (ERROR_PRIORITY);
			LSR |= error;
		}
        if(error&LSR_PARITY_ERROR_MASK) {
			parityErrors++;
		}
		if(error&LSR_OVERRUN_ERROR_MASK) {
			overrunErrors++;
			if(!GETFLAG(IF)) overrunIF0++;
#if SERIAL_DEBUG
			log_ser(dbg_serialtraffic,"rx overrun (IF=%d)", GETFLAG(IF)>0);
#endif
		}
		if(error&LSR_FRAMING_ERROR_MASK) {
			framingErrors++;
		}
		if(error&LSR_RX_BREAK_MASK) {
			breakErrors++;
		}
		// trigger status window error notification
		if(!errormsg_pending) {
			errormsg_pending=true;
			setEvent(SERIAL_ERRMSG_EVENT,1000);
		}
	} else {
		// no error
		if(FCR&FCR_ACTIVATE) {
			errorfifo->addb(error);
		}
	}
}

void CSerial::receiveByte (uint8_t data) {
	receiveByteEx(data,0);
}

/*****************************************************************************/
/* ByteTransmitting: Byte has made it from THR to TX.                       **/
/*****************************************************************************/
void CSerial::ByteTransmitting() {
	if(sync_guardtime) {
		//LOG_MSG("byte transmitting after guard");
		//if(txfifo->isEmpty()) LOG_MSG("Serial port: FIFO empty when it should not");
		sync_guardtime=false;
		txfifo->getb();
	} //else LOG_MSG("byte transmitting");
	if(txfifo->isEmpty())rise (TX_PRIORITY);
}


/*****************************************************************************/
/* ByteTransmitted: When a byte was sent, notify here.                      **/
/*****************************************************************************/
void CSerial::ByteTransmitted () {
	if(!txfifo->isEmpty()) {
		// there is more data
		uint8_t data = txfifo->getb();
#if SERIAL_DEBUG
		log_ser(dbg_serialtraffic,data<0x10?
			"\t\t\t\t\ttx 0x%02x (%u) (from buffer)":
			"\t\t\t\t\ttx 0x%02x (%c) (from buffer)",data,data);
#endif
		if (loopback) setEvent(SERIAL_TX_LOOPBACK_EVENT, bytetime);
		else transmitByte(data,false);
		if(txfifo->isEmpty())rise (TX_PRIORITY);

	} else {
#if SERIAL_DEBUG
		log_ser(dbg_serialtraffic,"tx buffer empty.");
#endif
		LSR |= LSR_TX_EMPTY_MASK;
	}
}

/*****************************************************************************/
/* Transmit Holding Register, also LSB of Divisor Latch (r/w)               **/
/*****************************************************************************/
void CSerial::Write_THR (uint8_t data) {
	// 0-7 transmit data
	
	if (LCR & LCR_DIVISOR_Enable_MASK) {
		// write to DLL
		baud_divider&=0xFF00;
		baud_divider |= data;
		changeLineProperties();
	} else {
		// write to THR
        clear (TX_PRIORITY);

		if(LSR & LSR_TX_EMPTY_MASK)
		{	// we were idle before
			//LOG_MSG("starting new transmit cycle");
			//if(sync_guardtime) LOG_MSG("Serial port internal error 1");
			//if(!(LSR & LSR_TX_EMPTY_MASK)) LOG_MSG("Serial port internal error 2");
			//if(txfifo->getUsage()) LOG_MSG("Serial port internal error 3");
			
			// need "warming up" time
			sync_guardtime=true;
			// block the fifo so it returns THR full (or not in case of FIFO on)
			txfifo->addb(data); 
			// transmit shift register is busy
			LSR &= (~LSR_TX_EMPTY_MASK);
			if(loopback) setEvent(SERIAL_THR_LOOPBACK_EVENT, bytetime/10);
			else {
#if SERIAL_DEBUG
				log_ser(dbg_serialtraffic,data<0x10?
					"\t\t\t\t\ttx 0x%02x (%u) [FIFO=%2d]":
					"\t\t\t\t\ttx 0x%02x (%c) [FIFO=%2d]",data,data,txfifo->getUsage());
#endif
				transmitByte (data,true);
			}
		} else {
			//  shift register is transmitting
			if(!txfifo->addb(data)) {
				// TX overflow
#if SERIAL_DEBUG
				log_ser(dbg_serialtraffic,"tx overflow");
#endif
				txOverrunErrors++;
				if(!errormsg_pending) {
					errormsg_pending=true;
					setEvent(SERIAL_ERRMSG_EVENT,1000);
				}
			}
		}
	}
}


/*****************************************************************************/
/* Receive Holding Register, also LSB of Divisor Latch (r/w)                **/
/*****************************************************************************/
Bitu CSerial::Read_RHR () {
	// 0-7 received data
	if (LCR & LCR_DIVISOR_Enable_MASK) return baud_divider&0xff;
	else {
		uint8_t data=rxfifo->getb();
		if(FCR&FCR_ACTIVATE) {
			uint8_t error=errorfifo->getb();
			if(error) errors_in_fifo--;
			// new error
			if(!rxfifo->isEmpty()) {
				error=errorfifo->probeByte();
				if(error) {
					LSR |= error;
					rise(ERROR_PRIORITY);
				}
			}
		}
		// Reading RHR resets the FIFO timeout
		clear (TIMEOUT_PRIORITY);
		// RX int. is cleared if the buffer holds less data than the threshold
		if(rxfifo->getUsage()<rx_interrupt_threshold)clear(RX_PRIORITY);
		removeEvent(SERIAL_RX_TIMEOUT_EVENT);
		if(!rxfifo->isEmpty()) setEvent(SERIAL_RX_TIMEOUT_EVENT,bytetime*4.0f);
		return data;
	}
}

/*****************************************************************************/
/* Interrupt Enable Register, also MSB of Divisor Latch (r/w)               **/
/*****************************************************************************/
// Modified by:
// - writing to it.
Bitu CSerial::Read_IER () {
	// 0	receive holding register (byte received)
	// 1	transmit holding register (byte sent)
	// 2	receive line status (overrun, parity error, frame error, break)
	// 3	modem status 
	// 4-7	0

	if (LCR & LCR_DIVISOR_Enable_MASK) return (Bitu)baud_divider>>8u;
	else return IER&0x0f;
}

void CSerial::Write_IER (uint8_t data) {
	if (LCR & LCR_DIVISOR_Enable_MASK) {	// write to DLM
		baud_divider&=0xff;
		baud_divider |= ((uint16_t)data)<<8;
		changeLineProperties();
	} else {
		// Retrigger TX interrupt
		if (txfifo->isEmpty()&& (data&TX_PRIORITY))
			waiting_interrupts |= TX_PRIORITY;
		
		IER = data&0xF;
		if((FCR&FCR_ACTIVATE)&&data&RX_PRIORITY) IER |= TIMEOUT_PRIORITY; 
		ComputeInterrupts();
	}
}

/*****************************************************************************/
/* Interrupt Status Register (r)                                            **/
/*****************************************************************************/
// modified by:
// - incoming interrupts
// - loopback mode
Bitu CSerial::Read_ISR () {
	// 0	0:interrupt pending 1: no interrupt
	// 1-3	identification
	//      011 LSR
	//		010 RXRDY
	//		110 RX_TIMEOUT
	//		001 TXRDY
	//		000 MSR
	// 4-7	0

	if(IER&Modem_Status_INT_Enable_MASK) updateMSR();
	uint8_t retval = ISR;

	// clear changes ISR!! mean..
	if(ISR==ISR_TX_VAL) clear(TX_PRIORITY);
	if(FCR&FCR_ACTIVATE) retval |= FIFO_STATUS_ACTIVE;

	return retval;
}

#define BIT_CHANGE_H(oldv,newv,bitmask) (!(oldv&bitmask) && (newv&bitmask))
#define BIT_CHANGE_L(oldv,newv,bitmask) ((oldv&bitmask) && !(newv&bitmask))

void CSerial::Write_FCR (uint8_t data) {
	if(BIT_CHANGE_H(FCR,data,FCR_ACTIVATE)) {
		// FIFO was switched on
		errors_in_fifo=0; // should already be 0
		errorfifo->setSize(fifosize);
		rxfifo->setSize(fifosize);
		txfifo->setSize(fifosize);
	} else if(BIT_CHANGE_L(FCR,data,FCR_ACTIVATE)) {
		// FIFO was switched off
		errors_in_fifo=0;
		errorfifo->setSize(1);
		rxfifo->setSize(1);
		txfifo->setSize(1);
		rx_interrupt_threshold=1;
	}
	FCR=data&0xCF;
	if(FCR&FCR_CLEAR_RX) {
		errors_in_fifo=0;
		errorfifo->clear();
		rxfifo->clear();
	}
	if(FCR&FCR_CLEAR_TX) txfifo->clear();
	if(FCR&FCR_ACTIVATE) {
		switch(FCR>>6) {
			case 0: rx_interrupt_threshold=1; break;
			case 1: rx_interrupt_threshold=4; break;
			case 2: rx_interrupt_threshold=8; break;
			case 3: rx_interrupt_threshold=14; break;
		}
	}
}

/*****************************************************************************/
/* Line Control Register (r/w)                                              **/
/*****************************************************************************/
// signal decoder configuration:
// - parity, stopbits, word length
// - send break
// - switch between RHR/THR and baud rate registers
// Modified by:
// - writing to it.
Bitu CSerial::Read_LCR () {
	// 0-1	word length
	// 2	stop bits
	// 3	parity enable
	// 4-5	parity type
	// 6	set break
	// 7	divisor latch enable
	return LCR;
}

void CSerial::Write_LCR (uint8_t data) {
	uint8_t lcr_old = LCR;
	LCR = data;
	if (((data ^ lcr_old) & LCR_PORTCONFIG_MASK) != 0) {
		changeLineProperties();
	}
	if (((data ^ lcr_old) & LCR_BREAK_MASK) != 0) {
		if(!loopback) setBreak ((LCR & LCR_BREAK_MASK)!=0);
		else {
			// TODO: set loopback break event to reveiveError after
		}
#if SERIAL_DEBUG
		log_ser(dbg_serialtraffic,((LCR & LCR_BREAK_MASK)!=0) ?
			"break on.":"break off.");
#endif
	}
}

/*****************************************************************************/
/* Modem Control Register (r/w)                                             **/
/*****************************************************************************/
// Set levels of RTS and DTR, as well as loopback-mode.
// Modified by: 
// - writing to it.
Bitu CSerial::Read_MCR () {
	// 0	-DTR
	// 1	-RTS
	// 2	-OP1
	// 3	-OP2
	// 4	loopback enable
	// 5-7	0
	uint8_t retval=0;
	if(dtr) retval|=MCR_DTR_MASK;
	if(rts) retval|=MCR_RTS_MASK;
	if(op1) retval|=MCR_OP1_MASK;
	if(op2) retval|=MCR_OP2_MASK;
	if(loopback) retval|=MCR_LOOPBACK_Enable_MASK;
	return retval;
}

void CSerial::Write_MCR (uint8_t data) {
	// WARNING: At the time setRTSDTR is called rts and dsr members are still wrong.
	if (data&FIFO_FLOWCONTROL) LOG_MSG("Warning: tried to activate hardware handshake.");
	bool new_dtr = (data & MCR_DTR_MASK)? true:false;
	bool new_rts = (data & MCR_RTS_MASK)? true:false;
	bool new_op1 = (data & MCR_OP1_MASK)? true:false;
	bool new_op2 = (data & MCR_OP2_MASK)? true:false;
	bool new_loopback = (data & MCR_LOOPBACK_Enable_MASK)? true:false;
	if (loopback != new_loopback) {
		if (new_loopback) setRTSDTR(false,false);
		else setRTSDTR(new_rts,new_dtr);
	}

	if (new_loopback) {	// is on:
		// DTR->DSR
		// RTS->CTS
		// OP1->RI
		// OP2->CD
		if (new_dtr != dtr && !d_dsr) {
			d_dsr = true;
			rise (MSR_PRIORITY);
		}
		if (new_dtr != dtr && !d_dsr) {
			d_dsr = true;
			rise (MSR_PRIORITY);
		}
		if (new_op1 != op1 && !d_ri) {
			// interrupt only at trailing edge
			if (!new_op1) {
				d_ri = true;
				rise (MSR_PRIORITY);
			}
		}
		if (new_op2 != op2 && !d_cd) {
			d_cd = true;
			rise (MSR_PRIORITY);
		}
	} else {
		// loopback is off
		if (new_rts != rts) {
			// RTS difference
			if (new_dtr != dtr) {
				// both difference

#if SERIAL_DEBUG
				log_ser(dbg_modemcontrol,"RTS %x.",new_rts);
				log_ser(dbg_modemcontrol,"DTR %x.",new_dtr);
#endif
				setRTSDTR(new_rts, new_dtr);
			} else {
				// only RTS

#if SERIAL_DEBUG
				log_ser(dbg_modemcontrol,"RTS %x.",new_rts);
#endif
				setRTS(new_rts);
			}
		} else if (new_dtr != dtr) {
			// only DTR
#if SERIAL_DEBUG
				log_ser(dbg_modemcontrol,"%DTR %x.",new_dtr);
#endif
			setDTR(new_dtr);
		}
	}
	// interrupt logic: if new_OP2 is 0, the IRQ line is tristated (pulled high)
	// which turns off the IRQ generation.
	if ((!op2) && new_op2) {
		// irq has been enabled (tristate high -> irq level)
		// Generate one if ComputeInterrupts has set irq_active to true
		if (irq_active) PIC_ActivateIRQ(irq);
	} else if (op2 && (!new_op2)) {
		// irq has been disabled (irq level -> tristate) 
		// Remove the IRQ signal if the irq was being generated before
		if (irq_active) PIC_DeActivateIRQ(irq); 
	}

	dtr=new_dtr;
	rts=new_rts;
	op1=new_op1;
	op2=new_op2;
	loopback=new_loopback;
}

/*****************************************************************************/
/* Line Status Register (r)                                                 **/
/*****************************************************************************/
// errors, tx registers status, rx register status
// modified by:
// - event from real serial port
// - loopback
Bitu CSerial::Read_LSR () {
	Bitu retval = LSR & (LSR_ERROR_MASK|LSR_TX_EMPTY_MASK);
	if(txfifo->isEmpty()) retval |= LSR_TX_HOLDING_EMPTY_MASK;
	if(!(rxfifo->isEmpty()))retval |= LSR_RX_DATA_READY_MASK;
	if(errors_in_fifo) retval |= FIFO_ERROR;
	LSR &= (~LSR_ERROR_MASK);			// clear error bits on read
	clear (ERROR_PRIORITY);
	return retval;
}

void CSerial::Write_MSR (uint8_t val) {
	d_cts = (val&MSR_dCTS_MASK)?true:false;
	d_dsr = (val&MSR_dDSR_MASK)?true:false;
	d_cd = (val&MSR_dCD_MASK)?true:false;
	d_ri = (val&MSR_dRI_MASK)?true:false;
}

/*****************************************************************************/
/* Modem Status Register (r)                                                **/
/*****************************************************************************/
// Contains status of the control input lines (CD, RI, DSR, CTS) and
// their "deltas": if level changed since last read delta = 1.
// modified by:
// - real values
// - write operation to MCR in loopback mode
Bitu CSerial::Read_MSR () {
	uint8_t retval=0;
	
	if (loopback) {
		
		if (rts) retval |= MSR_CTS_MASK;
		if (dtr) retval |= MSR_DSR_MASK;
		if (op1) retval |= MSR_RI_MASK;
		if (op2) retval |= MSR_CD_MASK;
	
	} else {

		updateMSR();
		if (cd) retval |= MSR_CD_MASK;
		if (ri) retval |= MSR_RI_MASK;
		if (dsr) retval |= MSR_DSR_MASK;
		if (cts) retval |= MSR_CTS_MASK;
	
	}
	// new delta flags
	if(d_cd) retval|=MSR_dCD_MASK;
	if(d_ri) retval|=MSR_dRI_MASK;
	if(d_cts) retval|=MSR_dCTS_MASK;
	if(d_dsr) retval|=MSR_dDSR_MASK;
	
	d_cd = false;
	d_ri = false;
	d_cts = false;
	d_dsr = false;
	
	clear (MSR_PRIORITY);
	return retval;
}

/*****************************************************************************/
/* Scratchpad Register (r/w)                                                **/
/*****************************************************************************/
// Just a memory register. Not much to do here.
Bitu CSerial::Read_SPR () {
	return SPR;
}

void CSerial::Write_SPR (uint8_t data) {
	SPR = data;
}

/*****************************************************************************/
/* Write_reserved                                                           **/
/*****************************************************************************/
void CSerial::Write_reserved (uint8_t data, uint8_t address) {
    (void)data;//UNUSED
    (void)address;//UNUSED
	/*LOG_UART("Serial%d: Write to reserved register, value 0x%x, register %x",
		COMNUMBER, data, address);*/
}

/*****************************************************************************/
/* MCR Access: returns circuit state as boolean.                            **/
/*****************************************************************************/
bool CSerial::getDTR () {
	if(loopback) return false;
	else return dtr;
}

bool CSerial::getRTS () {
	if(loopback) return false;
	else return rts;
}

/*****************************************************************************/
/* MSR Access                                                               **/
/*****************************************************************************/
bool CSerial::getRI () {
	return ri;
}

bool CSerial::getCD () {
	return cd;
}

bool CSerial::getDSR () {
	return dsr;
}

bool CSerial::getCTS () {
	return cts;
}

void CSerial::setRI (bool value) {
	if (value != ri) {

#if SERIAL_DEBUG
		log_ser(dbg_modemcontrol,"%RI  %x.",value);
#endif
		// don't change delta when in loopback mode
		ri=value;
		if(!loopback) {
            if(value==false) d_ri=true;
			if (msr_irq_mask & 0x04u) rise (MSR_PRIORITY);
		}
	}
	//else no change
}
void CSerial::setDSR (bool value) {
	if (value != dsr) {
#if SERIAL_DEBUG
		log_ser(dbg_modemcontrol,"DSR %x.",value);
#endif
		// don't change delta when in loopback mode
		dsr=value;
		if(!loopback) {
            d_dsr=true;
			if (msr_irq_mask & 0x02u) rise (MSR_PRIORITY);
		}
	}
	//else no change
}
void CSerial::setCD (bool value) {
	if (value != cd) {
#if SERIAL_DEBUG
		log_ser(dbg_modemcontrol,"CD  %x.",value);
#endif
		// don't change delta when in loopback mode
		cd=value;
		if(!loopback) {
            d_cd=true;
			if (msr_irq_mask & 0x08u) rise (MSR_PRIORITY);
		}
	}
	//else no change
}
void CSerial::setCTS (bool value) {
	if (value != cts) {
#if SERIAL_DEBUG
		log_ser(dbg_modemcontrol,"CTS %x.",value);
#endif
		// don't change delta when in loopback mode
		cts=value;
		if(!loopback) {
            d_cts=true;
			if (msr_irq_mask & 0x01u) rise (MSR_PRIORITY);
		}
	}
	//else no change
}

/*****************************************************************************/
/* Initialisation                                                           **/
/*****************************************************************************/
void CSerial::Init_Registers () {
	// The "power on" settings
	irq_active=false;
	waiting_interrupts = 0x0;

	uint32_t initbps = 9600;
	uint8_t bytesize = 8;
	char parity = 'N';
							  
	uint8_t lcrresult = 0;
	uint16_t baudresult = 0;

	IER = 0;
	ISR = 0x1;
	LCR = 0;
	//MCR = 0xff;
	loopback = true;
	dtr=true;
	rts=true;
	op1=true;
	op2=true;

	sync_guardtime=false;
	FCR=0xff;
	Write_FCR(0x00);


	LSR = 0x60;
	d_cts = true;	
	d_dsr = true;	
	d_ri = true;
	d_cd = true;	
	cts = true;	
	dsr = true;	
	ri = true;	
	cd = true;	

	SPR = 0xFF;

	baud_divider=0x0;

	// make lcr: byte size, parity, stopbits, baudrate

	if (bytesize == 5)
		lcrresult |= LCR_DATABITS_5;
	else if (bytesize == 6)
		lcrresult |= LCR_DATABITS_6;
	else if (bytesize == 7)
		lcrresult |= LCR_DATABITS_7;
	else
		lcrresult |= LCR_DATABITS_8;

	switch(parity)
	{
	case 'N':
	case 'n':
		lcrresult |= LCR_PARITY_NONE;
		break;
	case 'O':
	case 'o':
		lcrresult |= LCR_PARITY_ODD;
		break;
	case 'E':
	case 'e':
		lcrresult |= LCR_PARITY_EVEN;
		break;
	case 'M':
	case 'm':
		lcrresult |= LCR_PARITY_MARK;
		break;
	case 'S':
	case 's':
		lcrresult |= LCR_PARITY_SPACE;
		break;
	}

	// baudrate
	if (initbps > 0)
		baudresult = (uint16_t) (115200 / initbps);
	else
		baudresult = 12;			// = 9600 baud

	Write_MCR (0);
	Write_LCR (LCR_DIVISOR_Enable_MASK);
	Write_THR ((uint8_t) baudresult & 0xff);
	Write_IER ((uint8_t) (baudresult >> 8));
	Write_LCR (lcrresult);
	updateMSR();
	Read_MSR();
	PIC_DeActivateIRQ(irq);
}

CSerial::CSerial(Bitu id, CommandLine* cmd) {
	idnumber=id;
    InstallationSuccessful = false;
    bytetime = 0;
    waiting_interrupts = 0;
    baud_divider = 0;
    IER = 0;
    irq_active = false;
    ISR = 0;
    LCR = 0;
    dtr = false;
    rts = false;
    op1 = false;
    op2 = false;
    loopback = false;
    LSR = 0;
    SPR = 0;
    loopback_data = 0;
    errors_in_fifo = 0;
    rx_interrupt_threshold = 0;
    FCR = 0;
    sync_guardtime = false;

    d_cts=false;		// bit0: deltaCTS
    d_dsr=false;		// bit1: deltaDSR
    d_ri=false;			// bit2: deltaRI
    d_cd=false;			// bit3: deltaCD
    cts=false;			// bit4: CTS
    dsr=false;			// bit5: DSR
    ri=false;			// bit6: RI
    cd=false;			// bit7: CD

	std::string str;
	uint16_t base = serial_defaultaddr[id];
	if(cmd->FindStringBegin("base:",str,true)) base = (uint16_t)strtol(str.c_str(), NULL, 16);
	/* PC-98: COM1-COM3 are 8251s at their own ports (see PC98_RS232C below), not 8250s */
	if (IS_PC98_ARCH) base = 0;
	for (Bitu i=0; i<id; i++) if (base == serial_baseaddr[i]) base = 0;
	serial_baseaddr[id] = base;
	/* PC-98: COM1 IRQ 4, the PC-9861K factory settings INT0 (IRQ 3) for COM2 and INT5 (IRQ 12) for COM3 */
	const Bitu default_irq = IS_PC98_ARCH ? ((id == 0) ? 4 : (id == 1) ? 3 : 12) : serial_defaultirq[id];
	irq = default_irq;
	getBituSubstring("irq:",&irq, cmd);
	if (irq < 2 || irq > 15) irq = default_irq;

#if SERIAL_DEBUG
	dbg_serialtraffic = cmd->FindExist("dbgtr", false);
	dbg_modemcontrol  = cmd->FindExist("dbgmd", false);
	dbg_register      = cmd->FindExist("dbgreg", false);
	dbg_interrupt     = cmd->FindExist("dbgirq", false);
	dbg_aux			  = cmd->FindExist("dbgaux", false);
	
	if(cmd->FindExist("dbgall", false)) {
		dbg_serialtraffic= 
		dbg_modemcontrol= 
		dbg_register=
		dbg_interrupt=
		dbg_aux= true;
	}


	if(dbg_serialtraffic|dbg_modemcontrol|dbg_register|dbg_interrupt|dbg_aux)
		debugfp=OpenCaptureFile("serlog",".serlog.txt");
	else debugfp = nullptr;

	if (!debugfp) {
		dbg_serialtraffic= 
		dbg_modemcontrol= 
		dbg_register=
		dbg_interrupt=
		dbg_aux= false;
	} else {
		std::string cleft;
		cmd->GetStringRemain(cleft);

		log_ser(true,"Serial%d: BASE %3x, IRQ %d, initstring \"%s\"\r\n\r\n",
			COMNUMBER,base,irq,cleft.c_str());
	}
#endif
	fifosize=16;

	errorfifo = new MyFifo(fifosize);
	rxfifo = new MyFifo(fifosize);
	txfifo = new MyFifo(fifosize);

	mydosdevice=NULL;
	errormsg_pending=false;
	framingErrors=0;
	parityErrors=0;
	overrunErrors=0;
	txOverrunErrors=0;
	overrunIF0=0;
	breakErrors=0;
	LOG_MSG("Serial%d: BASE %xh",(int)id+1,(int)base);
	
	if (base != 0) {
		for (Bitu i = 0; i <= 7; i++) {
			WriteHandler[i].Install (i + base, SERIAL_Write, IO_MB);
			ReadHandler[i].Install (i + base, SERIAL_Read, IO_MB);
		}
	}
}

/* PC-98 RS-232C: Intel 8251 USARTs in front of the CSerial of a COM port and its backend. The 8251
 * registers are mapped onto the 8250 model of CSerial:
 *
 * - The mode byte gives the character format and the clock factor (x1/x16/x64); the command byte TxEN,
 *   DTR, RxE, SBRK, ER, RTS, IR.
 * - The interrupt enables are bits 0-2 (RxRDY, TxEMPTY, TxRDY) of a control port.
 * - CI, CS and CD are read as bits 7-5 of a control port, active low. DSR is status bit 7.
 *
 * Only asynchronous mode is supported. Sync characters after a synchronous mode byte are skipped, which is
 * how the usual 00h 00h 00h 40h reset sequence gets the 8251 back to expecting a mode byte.
 *
 * COM1 is the built-in port: data 30h, status/mode/command 32h, baud rate clock from PIT channel 2
 * (ports 75h/77h), interrupt enables in the system 8255 port C (port 35h), CI/CS/CD in port B (33h),
 * IRQ 4. The undocumented extensions of later PC-9821 models (Kodaka/Kono's I/O notes) are emulated too:
 * - Port 34h (PC-9821Af and later): bit 7 selects signal change interrupts, which replace the TxRDY,
 *   TxEMPTY and RxRDY interrupts; bits 5-3 enable them for CD, DSR and CTS; bits 2-0 read CD, DSR and
 *   CTS. These map onto the modem status interrupt. The notes do not say how the interrupt is
 *   acknowledged or the polarity of bits 2-0: here reading port 34h in that mode acknowledges it (as
 *   reading the MSR does), and the bits read 1 for an active signal.
 * - FIFO mode (PC-9821An and later), ports 130h-138h: 138h bit 0 turns it on, bits 1-2 reset the FIFOs;
 *   130h data, 132h line status, 134h modem status, 136h interrupt identification. These are the
 *   16550 FIFO, LSR, MSR and IIR of CSerial, with the line status bits rearranged. 136h bit 6 changes on
 *   every read, which is how software detects the FIFO. Ports 30h/32h keep working in FIFO mode.
 * - V-FAST mode, port 13Ah: bit 7 on takes the rate from bits 3-0 (115200 bps divided by them) instead
 *   of PIT channel 2 and the 8251 factor.
 *
 * COM2 and COM3 are the two channels of an extension board, present when "pc-98 rs-232c board" names
 * one and serial2/serial3 are not disabled. The PC-9861K: channel 2 data B1h, status/mode/command B3h, control B0h; channel 3 data B9h,
 * status/mode/command BBh, control B2h. The control port reads CI/CS/CD in bits 7-5 and the interrupt
 * level jumper in bits 1-0, and takes the interrupt enables in bits 2-0 (named masks in the notes; taken
 * here as enables like port 35h). The baud rate clock is a jumper on the board: rate:<bps> in the serial
 * parameters (default 9600) is the rate with the x16 factor. The interrupt level is irq:<n>, one of the
 * board's jumper settings: channel 2 INT0 (IRQ 3, factory setting), INT1 (5), INT2 (6), INT3 (9);
 * channel 3 INT0 (3), INT4 (taken as INT41, IRQ 10), INT5 (12, factory setting), INT6 (13).
 *
 * The PC-9801-101 is a PC-9861K with FIFO mode added (undocumented, from the same notes): ports B4h/B5h
 * (channel 2) and B6h/B7h (channel 3) are index/data pairs for registers 0 data, 1 line status, 2 modem
 * status, 3 interrupt identification, 4 FIFO control, 5 speed; the same registers as COM1's ports
 * 130h-138h, with register 5 taking the rate from a table (bits 3-0, 0011b 75 to 1111b 115200 bps) when
 * DIP switch 2-2 is on. Port B8h reads the DIP switches: 2-2 reads on, 2-1 (shared interrupt mode) off,
 * so the interrupt flags in bits 1-0 read 0. The Plug and Play EEPROM (bit 4, port BAh) is not emulated:
 * DO reads 1. While register 5 bits 3-0 are below 0011b the rate jumper applies. */
enum { PC98_RS232C_BOARD_NONE = 0, PC98_RS232C_BOARD_9861K, PC98_RS232C_BOARD_9801_101 };
static unsigned int pc98_rs232c_board = PC98_RS232C_BOARD_NONE;

static struct PC98_RS232C_8251 {
	bool			expect_mode = true;
	unsigned int		sync_left = 0;
	uint8_t			mode = 0x4E;	/* async x16, 8 bits, no parity, 1 stop bit */
	uint8_t			cmd = 0x00;
	uint8_t			err = 0x00;	/* PE/OE/FE status bits, kept until an error reset */
	uint8_t			irq_enable = 0x00; /* port 35h, B0h or B2h bits 0-2 */
	uint8_t			ext_irq = 0x00;	/* COM1: port 34h bits 7, 5-3 */
	uint8_t			fifo_ctl = 0x00; /* COM1 port 138h, PC-9801-101 register 4: bit 0 */
	uint8_t			vfast = 0x00;	/* COM1 port 13Ah (V-FAST), PC-9801-101 register 5 (speed) */
	bool			iir_toggle = false; /* COM1 port 136h, PC-9801-101 register 3: bit 6 */
	uint8_t			fifo_index = 0;	/* PC-9801-101: register index at B4h/B6h */
	uint32_t		rate = 9600;	/* COM2/COM3: board clock / 16 */
	uint8_t			irq_code = 0;	/* COM2/COM3: interrupt level jumper, control port bits 1-0 */
} pc98_rs232c[3];

uint32_t PIT2_GetAssignedCounter(void);

static void PC98_RS232C_ApplyLine(unsigned int ch) {
	CSerial *s = serialports[ch];
	PC98_RS232C_8251 &u = pc98_rs232c[ch];
	if (s == NULL || u.expect_mode) return;

	static const unsigned int factors[4] = { 1, 1, 16, 64 };
	uint16_t div;
	if (ch == 0 && (u.vfast & 0x80u)) {
		/* V-FAST: 1100b 9600, 1000b 14400, 0110b 19200, 0100b 28800, 0011b 38400, 0010b 57600,
		 * 0001b 115200 bps. 0000b is not listed and is taken as 0001b. */
		div = u.vfast & 0x0Fu;
		if (div == 0) div = 1;
	}
	else if (ch != 0 && pc98_rs232c_board == PC98_RS232C_BOARD_9801_101 && (u.vfast & 0x0Fu) >= 3u) {
		/* PC-9801-101 speed register: 0011b 75 ... 1010b 9600, 1011b 14400, 1100b 19200, 1101b 38400,
		 * 1110b 57600, 1111b 115200 bps */
		static const uint16_t divs[16] = { 0, 0, 0, 1536, 768, 384, 192, 96, 48, 24, 12, 8, 6, 3, 2, 1 };
		div = divs[u.vfast & 0x0Fu];
	}
	else {
		double baud;
		if (ch == 0) {
			uint32_t count = PIT2_GetAssignedCounter();
			if (count == 0) count = 0x10000;
			baud = (double)PIT_TICK_RATE / count / factors[u.mode & 3u];
		}
		else {
			baud = (double)u.rate * 16.0 / factors[u.mode & 3u];
		}
		double divf = 115200.0 / baud + 0.5;
		if (divf < 1.0) divf = 1.0;
		if (divf > 65535.0) divf = 65535.0;
		div = (uint16_t)divf;
	}

	uint8_t lcr = (uint8_t)((u.mode >> 2u) & 3u);		/* character length */
	if (u.mode & 0x10u) lcr |= 0x08u;			/* parity enable */
	if (u.mode & 0x20u) lcr |= 0x10u;			/* even parity */
	if ((u.mode >> 6u) >= 2u) lcr |= 0x04u;			/* 1.5 or 2 stop bits */
	if (u.cmd & 0x08u) lcr |= 0x40u;			/* send break */

	s->Write_LCR(lcr | 0x80u);
	s->Write_THR(div & 0xFFu);
	s->Write_IER(div >> 8u);
	s->Write_LCR(lcr);
}

static void PC98_RS232C_ApplyControl(unsigned int ch) {
	CSerial *s = serialports[ch];
	const PC98_RS232C_8251 &u = pc98_rs232c[ch];
	if (s == NULL) return;

	/* OP2 always on: it gates the IRQ in the 8250 model, the 8251 has the enables in a control port instead */
	s->Write_MCR((uint8_t)(((u.cmd & 0x02u) ? 0x01u : 0x00u) | ((u.cmd & 0x20u) ? 0x02u : 0x00u) | 0x08u));

	uint8_t ier = 0;
	if (u.ext_irq & 0x80u) {
		/* port 34h signal change interrupts: CD (bit 5), DSR (bit 4), CTS (bit 3) */
		s->msr_irq_mask = (uint8_t)(((u.ext_irq & 0x20u) ? 0x08u : 0x00u) |
			((u.ext_irq & 0x10u) ? 0x02u : 0x00u) | ((u.ext_irq & 0x08u) ? 0x01u : 0x00u));
		if (s->msr_irq_mask != 0) ier |= 0x08u;
	}
	else {
		s->msr_irq_mask = 0x0F;
		if ((u.irq_enable & 0x01u) && (u.cmd & 0x04u)) ier |= 0x01u; /* RxRDY */
		if ((u.irq_enable & 0x06u) && (u.cmd & 0x01u)) ier |= 0x02u; /* TxRDY/TxEMPTY */
	}
	s->Write_IER(ier);
}

/* port 35h bits 0-2 changed (system 8255 port C) */
void PC98_RS232C_SetInterruptEnable(uint8_t bits) {
	pc98_rs232c[0].irq_enable = bits & 7u;
	PC98_RS232C_ApplyControl(0);
}

/* PIT channel 2 was reprogrammed */
void PC98_RS232C_BaudChanged(void) {
	PC98_RS232C_ApplyLine(0);
}

/* CI, CS, CD, active low, in bits 7-5 (port 33h for COM1, B0h/B2h for COM2/COM3) */
static uint8_t PC98_RS232C_SignalBits(unsigned int ch) {
	CSerial *s = serialports[ch];
	if (s == NULL) return 0xE0;
	return (uint8_t)((s->getRI() ? 0x00u : 0x80u) | (s->getCTS() ? 0x00u : 0x40u) | (s->getCD() ? 0x00u : 0x20u));
}

uint8_t PC98_RS232C_Port33Bits(void) {
	return PC98_RS232C_SignalBits(0);
}

/* data and status/mode/command ports of each channel */
static unsigned int PC98_RS232C_Channel(Bitu port) {
	switch (port) {
		case 0xB1: case 0xB3: return 1;
		case 0xB9: case 0xBB: return 2;
		default: return 0;
	}
}

static bool PC98_RS232C_IsData(Bitu port) {
	return port == 0x30 || port == 0xB1 || port == 0xB9;
}

static Bitu PC98_RS232C_Read(Bitu port,Bitu /*iolen*/) {
	const unsigned int ch = PC98_RS232C_Channel(port);
	CSerial *s = serialports[ch];
	PC98_RS232C_8251 &u = pc98_rs232c[ch];

	if (PC98_RS232C_IsData(port)) {
		if (s == NULL) return 0xFF;
		return s->Read_RHR();
	}

	/* status */
	if (s == NULL) return 0x05; /* TxRDY, TxEMPTY */
	const uint8_t lsr = (uint8_t)s->Read_LSR();
	if (lsr & 0x04u) u.err |= 0x08u; /* parity error */
	if (lsr & 0x02u) u.err |= 0x10u; /* overrun error */
	if (lsr & 0x08u) u.err |= 0x20u; /* framing error */
	return	((lsr & 0x20u) ? 0x01u : 0x00u) |	/* TxRDY: transmit buffer empty */
		((lsr & 0x01u) ? 0x02u : 0x00u) |	/* RxRDY */
		((lsr & 0x40u) ? 0x04u : 0x00u) |	/* TxEMPTY */
		u.err |
		((lsr & 0x10u) ? 0x40u : 0x00u) |	/* break detect */
		(s->getDSR() ? 0x80u : 0x00u);
}

static void PC98_RS232C_Write(Bitu port,Bitu val,Bitu /*iolen*/) {
	const unsigned int ch = PC98_RS232C_Channel(port);
	CSerial *s = serialports[ch];
	PC98_RS232C_8251 &u = pc98_rs232c[ch];

	if (PC98_RS232C_IsData(port)) {
		if (s != NULL) s->Write_THR((uint8_t)val);
		return;
	}

	if (u.expect_mode) {
		u.mode = (uint8_t)val;
		u.expect_mode = false;
		if ((val & 3u) == 0u) /* synchronous mode: one or two sync characters follow */
			u.sync_left = (val & 0x80u) ? 1u : 2u;
		PC98_RS232C_ApplyLine(ch);
	}
	else if (u.sync_left != 0) {
		u.sync_left--;
	}
	else if (val & 0x40u) { /* internal reset: expect a mode byte next */
		u.expect_mode = true;
		u.cmd = 0;
		u.err = 0;
		PC98_RS232C_ApplyControl(ch);
	}
	else {
		const bool brk_changed = ((u.cmd ^ (uint8_t)val) & 0x08u) != 0;
		if (val & 0x10u) u.err = 0; /* error reset */
		u.cmd = (uint8_t)(val & 0xAFu);
		PC98_RS232C_ApplyControl(ch);
		if (brk_changed) PC98_RS232C_ApplyLine(ch);
	}
}

/* PC-9861K control ports: B0h channel 2, B2h channel 3 */
static Bitu PC98_RS232C_Board_Read(Bitu port,Bitu /*iolen*/) {
	const unsigned int ch = (port == 0xB0) ? 1 : 2;
	return PC98_RS232C_SignalBits(ch) | pc98_rs232c[ch].irq_code;
}

static void PC98_RS232C_Board_Write(Bitu port,Bitu val,Bitu /*iolen*/) {
	const unsigned int ch = (port == 0xB0) ? 1 : 2;
	pc98_rs232c[ch].irq_enable = (uint8_t)(val & 7u);
	PC98_RS232C_ApplyControl(ch);
}

/* port 34h: extended interrupt control */
static Bitu PC98_RS232C_Ext_Read(Bitu /*port*/,Bitu /*iolen*/) {
	CSerial *s = serialports[0];
	PC98_RS232C_8251 &u = pc98_rs232c[0];
	uint8_t r = u.ext_irq;
	if (s != NULL) {
		if (u.ext_irq & 0x80u) s->Read_MSR(); /* acknowledges the signal change interrupt */
		r |= (uint8_t)((s->getCD() ? 0x04u : 0x00u) | (s->getDSR() ? 0x02u : 0x00u) | (s->getCTS() ? 0x01u : 0x00u));
	}
	return r;
}

static void PC98_RS232C_Ext_Write(Bitu /*port*/,Bitu val,Bitu /*iolen*/) {
	pc98_rs232c[0].ext_irq = (uint8_t)(val & 0xB8u);
	PC98_RS232C_ApplyControl(0);
}

/* FIFO mode registers: 0 data, 1 line status, 2 modem status, 3 interrupt identification, 4 FIFO control,
 * 5 V-FAST (COM1) or speed (PC-9801-101). COM1 has them at ports 130h-13Ah, the PC-9801-101 behind an
 * index port. */
static uint8_t PC98_RS232C_FIFOReg_Read(unsigned int ch,unsigned int reg) {
	CSerial *s = serialports[ch];
	PC98_RS232C_8251 &u = pc98_rs232c[ch];

	if (reg == 4) return u.fifo_ctl;
	if (reg == 5) return u.vfast;
	if (reg == 3) {
		/* bit 6 toggles on every read (FIFO present), bit 5 reads 0, bits 3-0 as the 16550 IIR */
		u.iir_toggle = !u.iir_toggle;
		const uint8_t iir = (s != NULL && (u.fifo_ctl & 1u)) ? (uint8_t)(s->Read_ISR() & 0x0Fu) : 0x01u;
		return (uint8_t)((u.iir_toggle ? 0x40u : 0x00u) | iir);
	}
	/* the data and status registers only work in FIFO mode */
	if (s == NULL || !(u.fifo_ctl & 1u)) return 0xFF;

	switch (reg) {
		case 0:
			return (uint8_t)s->Read_RHR();
		case 1: {
			const uint8_t lsr = (uint8_t)s->Read_LSR();
			return (uint8_t)(((lsr & 0x10u) ? 0x80u : 0x00u) |	/* break received */
				((lsr & 0x04u) ? 0x20u : 0x00u) |	/* parity error */
				((lsr & 0x02u) ? 0x10u : 0x00u) |	/* overrun error */
				((lsr & 0x01u) ? 0x04u : 0x00u) |	/* RxRDY */
				((lsr & 0x20u) ? 0x02u : 0x00u) |	/* TxRDY */
				((lsr & 0x40u) ? 0x01u : 0x00u));	/* TxEMPTY */
		}
		case 2:
			return (uint8_t)s->Read_MSR(); /* same layout as the 16550 MSR */
		default:
			return 0xFF;
	}
}

static void PC98_RS232C_FIFOReg_Write(unsigned int ch,unsigned int reg,uint8_t val) {
	CSerial *s = serialports[ch];
	PC98_RS232C_8251 &u = pc98_rs232c[ch];

	switch (reg) {
		case 0:
			if (s != NULL && (u.fifo_ctl & 1u)) s->Write_THR(val);
			break;
		case 4:
			u.fifo_ctl = (uint8_t)(val & 1u);
			if (s != NULL) {
				s->Write_FCR((uint8_t)(val & 7u)); /* FIFO on, reset receive and transmit FIFOs */
				PC98_RS232C_ApplyControl(ch); /* the FIFO timeout interrupt follows the RxRDY enable */
			}
			break;
		case 5:
			u.vfast = (uint8_t)(val & ((ch == 0) ? 0x8Fu : 0x3Fu));
			PC98_RS232C_ApplyLine(ch);
			break;
		default:
			break;
	}
}

/* ports 130h-13Ah: FIFO mode and V-FAST mode of COM1 */
static Bitu PC98_RS232C_FIFO_Read(Bitu port,Bitu /*iolen*/) {
	return PC98_RS232C_FIFOReg_Read(0,(unsigned int)(port - 0x130) / 2u);
}

static void PC98_RS232C_FIFO_Write(Bitu port,Bitu val,Bitu /*iolen*/) {
	PC98_RS232C_FIFOReg_Write(0,(unsigned int)(port - 0x130) / 2u,(uint8_t)val);
}

/* PC-9801-101: B4h/B5h channel 2, B6h/B7h channel 3 index/data */
static Bitu PC98_RS232C_101_Read(Bitu port,Bitu /*iolen*/) {
	const unsigned int ch = (port < 0xB6) ? 1 : 2;
	if (!(port & 1u)) return pc98_rs232c[ch].fifo_index;
	return PC98_RS232C_FIFOReg_Read(ch,pc98_rs232c[ch].fifo_index);
}

static void PC98_RS232C_101_Write(Bitu port,Bitu val,Bitu /*iolen*/) {
	const unsigned int ch = (port < 0xB6) ? 1 : 2;
	if (!(port & 1u)) pc98_rs232c[ch].fifo_index = (uint8_t)val;
	else PC98_RS232C_FIFOReg_Write(ch,pc98_rs232c[ch].fifo_index,(uint8_t)val);
}

/* PC-9801-101 port B8h: EEPROM DO (bit 4, reads 1), DIP switch 2-2 on (bit 3 = 0), 2-1 off (bit 2 = 1),
 * no shared interrupt flags */
static Bitu PC98_RS232C_101_Board_Read(Bitu /*port*/,Bitu /*iolen*/) {
	return 0x14;
}

static void PC98_RS232C_101_Board_Write(Bitu /*port*/,Bitu /*val*/,Bitu /*iolen*/) {
}

static IO_ReadHandleObject PC98_RS232C_ReadHandler[20];
static bool pc98_rs232c_b8_installed = false;
static bool pc98_rs232c_board_installed[2] = { false, false };
static IO_WriteHandleObject PC98_RS232C_WriteHandler[20];

static void PC98_RS232C_InstallPort(unsigned int &n,Bitu port,IO_ReadHandler rd,IO_WriteHandler wr) {
	PC98_RS232C_ReadHandler[n].Install(port,rd,IO_MB);
	PC98_RS232C_WriteHandler[n].Install(port,wr,IO_MB);
	n++;
}

/* COM1, always present */
static void PC98_RS232C_Install(void) {
	for (unsigned int i=0;i < 3;i++) pc98_rs232c[i] = PC98_RS232C_8251();
	pc98_rs232c_b8_installed = false;
	pc98_rs232c_board_installed[0] = pc98_rs232c_board_installed[1] = false;
	for (unsigned int i=0;i < 20;i++) {
		PC98_RS232C_ReadHandler[i].Uninstall();
		PC98_RS232C_WriteHandler[i].Uninstall();
	}
	unsigned int n = 0;
	PC98_RS232C_InstallPort(n,0x30,PC98_RS232C_Read,PC98_RS232C_Write);
	PC98_RS232C_InstallPort(n,0x32,PC98_RS232C_Read,PC98_RS232C_Write);
	PC98_RS232C_InstallPort(n,0x34,PC98_RS232C_Ext_Read,PC98_RS232C_Ext_Write);
	for (unsigned int i=0;i < 6;i++)
		PC98_RS232C_InstallPort(n,0x130+(i*2),PC98_RS232C_FIFO_Read,PC98_RS232C_FIFO_Write);
}

/* the PC-9861K channels (1 = COM2, 2 = COM3) whose CSerial exists, with their jumper settings taken from
 * the serial parameters */
static void PC98_RS232C_InstallBoard(unsigned int ch,CommandLine *cmd) {
	static const uint8_t irqs[2][4] = {
		{ 3, 5, 6, 9 },		/* channel 2: INT0-INT3 */
		{ 3, 10, 12, 13 }	/* channel 3: INT0, INT4 (INT41), INT5, INT6 */
	};
	CSerial *s = serialports[ch];
	PC98_RS232C_8251 &u = pc98_rs232c[ch];
	if (s == NULL) return;

	Bitu rate = 9600;
	u.rate = 9600;
	if (CSerial::getBituSubstring("rate:",&rate,cmd) && rate >= 50 && rate <= 115200) u.rate = (uint32_t)rate;

	unsigned int code = 0;
	while (code < 4 && irqs[ch-1][code] != s->irq) code++;
	if (code == 4) {
		const unsigned int factory = (ch == 1) ? 0 : 2;
		LOG_MSG("Serial%u: IRQ %u is not a PC-9861K jumper setting, using IRQ %u",ch+1,(unsigned int)s->irq,irqs[ch-1][factory]);
		code = factory;
		s->irq = irqs[ch-1][code];
	}
	u.irq_code = (uint8_t)code; /* INT0 reads 00b */

	if (pc98_rs232c_board_installed[ch-1]) return; /* the SERIAL command replaced the port */
	pc98_rs232c_board_installed[ch-1] = true;
	unsigned int n = 9 + (ch-1)*5;
	const Bitu ctl = (ch == 1) ? 0xB0 : 0xB2, data = (ch == 1) ? 0xB1 : 0xB9;
	PC98_RS232C_InstallPort(n,ctl,PC98_RS232C_Board_Read,PC98_RS232C_Board_Write);
	PC98_RS232C_InstallPort(n,data,PC98_RS232C_Read,PC98_RS232C_Write);
	PC98_RS232C_InstallPort(n,data+2,PC98_RS232C_Read,PC98_RS232C_Write);
	if (pc98_rs232c_board == PC98_RS232C_BOARD_9801_101) {
		const Bitu index = (ch == 1) ? 0xB4 : 0xB6;
		PC98_RS232C_InstallPort(n,index,PC98_RS232C_101_Read,PC98_RS232C_101_Write);
		PC98_RS232C_InstallPort(n,index+1,PC98_RS232C_101_Read,PC98_RS232C_101_Write);
		if (!pc98_rs232c_b8_installed) {
			unsigned int b = 19;
			pc98_rs232c_b8_installed = true;
			PC98_RS232C_InstallPort(b,0xB8,PC98_RS232C_101_Board_Read,PC98_RS232C_101_Board_Write);
		}
	}
	PC98_RS232C_ApplyControl(ch);
}

/* save states: the 8251 state of the three channels, applied to the serial ports on load. The rate and
 * interrupt level jumpers are configuration and are kept. The serial ports themselves (CSerial and the
 * backends) are not in save states. Optional, so states from before it still load (the 8251 state is then
 * left as it is). Loaded after IntTimer10 (components load in name order), which COM1's rate needs. */
namespace {
class SerializePC98RS232C : public SerializeGlobalPOD {
public:
	SerializePC98RS232C() : SerializeGlobalPOD("PC98_RS232C") {}

	bool optional() const override { return true; }

private:
	static const uint8_t version = 1;

	void getBytes(std::ostream& stream) override {
		SerializeGlobalPOD::getBytes(stream);
		const uint8_t v = version;
		WRITE_POD(&v,v);
		WRITE_POD(&pc98_rs232c,pc98_rs232c);
	}

	void setBytes(std::istream& stream) override {
		SerializeGlobalPOD::setBytes(stream);
		uint8_t v = 0;
		READ_POD(&v,v);
		if (v != version) {
			LOG_MSG("PC-98 RS-232C: save state version %u not supported, 8251 state not loaded",(unsigned int)v);
			return;
		}
		PC98_RS232C_8251 saved[3];
		READ_POD(&saved,saved);
		for (unsigned int ch=0;ch < 3;ch++) {
			const uint32_t rate = pc98_rs232c[ch].rate;
			const uint8_t irq_code = pc98_rs232c[ch].irq_code;
			pc98_rs232c[ch] = saved[ch];
			pc98_rs232c[ch].rate = rate;
			pc98_rs232c[ch].irq_code = irq_code;
			if (!IS_PC98_ARCH || serialports[ch] == NULL) continue;
			serialports[ch]->Write_FCR((uint8_t)(pc98_rs232c[ch].fifo_ctl & 1u));
			PC98_RS232C_ApplyLine(ch);
			PC98_RS232C_ApplyControl(ch);
		}
	}
} dummy_pc98_rs232c;
}

/* the SERIAL command created a new CSerial for a PC-98 port: give it the 8251 state of the channel (and
 * for COM2/COM3 the board's jumper settings from the new parameters, installing the board's ports if the
 * channel was disabled at startup) */
static void PC98_RS232C_PortReplaced(unsigned int ch,CommandLine *cmd) {
	CSerial *s = serialports[ch];
	if (s == NULL) return;
	if (ch != 0) PC98_RS232C_InstallBoard(ch,cmd);
	if (pc98_rs232c[ch].fifo_ctl & 1u) s->Write_FCR(0x01);
	PC98_RS232C_ApplyLine(ch);
	PC98_RS232C_ApplyControl(ch);
}

bool CSerial::getBituSubstring(const char* name,Bitu* data, CommandLine* cmd) {
	std::string tmpstring;
	if(!(cmd->FindStringBegin(name,tmpstring,false))) return false;
	const char* tmpchar=tmpstring.c_str();

	unsigned int tmp;
	if(sscanf(tmpchar,"%u",&tmp)!=1) return false;
	*data = (Bitu)tmp;
	return true;
}

void CSerial::registerDOSDevice() {
#if !defined(OSFREE)
	if (mydosdevice == NULL) {
		LOG(LOG_MISC,LOG_DEBUG)("COM%d: Registering DOS device",(int)idnumber+1);
		mydosdevice = new device_COM(this);
		DOS_AddDevice(mydosdevice);
	}
#endif
}

void CSerial::unregisterDOSDevice() {
#if !defined(OSFREE)
	if (mydosdevice != NULL) {
		LOG(LOG_MISC,LOG_DEBUG)("COM%d: Unregistering DOS device",(int)idnumber+1);
		DOS_DelDevice(mydosdevice); // deletes the pointer for us!
		mydosdevice=NULL;
	}
#endif
}

CSerial::~CSerial(void) {
	unregisterDOSDevice();
	for(uint8_t i = 0; i <= SERIAL_BASE_EVENT_COUNT; i++)
		removeEvent(i);

	if (rxfifo != NULL) {
		delete rxfifo;
		rxfifo = NULL;
	}
	if (txfifo != NULL) {
		delete txfifo;
		txfifo = NULL;
	}
	if (errorfifo != NULL) {
		delete errorfifo;
		errorfifo = NULL;
	}
}

bool CSerial::Getchar(uint8_t* data, uint8_t* lsr, bool wait_dsr, Bitu timeout) {
	double starttime=PIC_FullIndex();
	// wait for DSR on
	if(wait_dsr) {
		while((!(Read_MSR()&0x20))&&(starttime>PIC_FullIndex()-timeout))
			CALLBACK_IdleUntil(PIC_FullIndex()+0.05);
		if(!(starttime>PIC_FullIndex()-timeout)) {
#if SERIAL_DEBUG
			log_ser(dbg_aux,"Getchar status timeout: MSR 0x%x",Read_MSR());
#endif
			return false;
		}
	}
	// wait for a byte to arrive
	while((!((*lsr=(uint8_t)Read_LSR())&0x1))&&(starttime>PIC_FullIndex()-timeout))
		CALLBACK_IdleUntil(PIC_FullIndex()+0.05);
	
	if(!(starttime>PIC_FullIndex()-timeout)) {
#if SERIAL_DEBUG
		log_ser(dbg_aux,"Getchar data timeout: MSR 0x%x",Read_MSR());
#endif
		return false;
	}
	*data=(uint8_t)Read_RHR();

#if SERIAL_DEBUG
	log_ser(dbg_aux,"Getchar read 0x%x",*data);
#endif
	return true;
}


bool CSerial::Putchar(uint8_t data, bool wait_dsr, bool wait_cts, Bitu timeout) {
	
	double starttime=PIC_FullIndex();
	// wait for it to become empty
	while(!(Read_LSR()&0x20)) {
		CALLBACK_IdleUntil(PIC_FullIndex()+0.05);
	}
	// wait for DSR+CTS on
	if(wait_dsr||wait_cts) {
		if(wait_dsr&&wait_cts) {
			while(((Read_MSR()&0x30)!=0x30)&&(starttime>PIC_FullIndex()-timeout))
				CALLBACK_IdleUntil(PIC_FullIndex()+0.05);
		} else if(wait_dsr) {
			while(!(Read_MSR()&0x20)&&(starttime>PIC_FullIndex()-timeout))
				CALLBACK_IdleUntil(PIC_FullIndex()+0.05);
		} else if(wait_cts) {
			while(!(Read_MSR()&0x10)&&(starttime>PIC_FullIndex()-timeout))
				CALLBACK_IdleUntil(PIC_FullIndex()+0.05);
		} 
		if(!(starttime>PIC_FullIndex()-timeout)) {
#if SERIAL_DEBUG
			log_ser(dbg_aux,"Putchar timeout: MSR 0x%x",Read_MSR());
#endif
			return false;
		}
	}
	Write_THR(data);

#if SERIAL_DEBUG
	log_ser(dbg_aux,"Putchar 0x%x",data);
#endif

	return true;
}

void BIOS_PnP_ComPortRegister(Bitu port,Bitu irq);
void BIOS_SetCOMPort(Bitu port, uint16_t baseaddr);

void BIOS_Post_register_comports_PNP() {
	unsigned int i;

	for (i=0;i < 9;i++) {
		if (serialports[i] != NULL && serial_baseaddr[i]) {
			BIOS_PnP_ComPortRegister(serial_baseaddr[i],serialports[i]->irq);
		}
	}
}

Bitu bios_post_comport_count() {
	Bitu count = 0;
	unsigned int i;

	for (i=0;i < 9;i++) {
		if (serialports[i] != NULL && serial_baseaddr[i])
			count++;
	}

	return count;
}

/* at BIOS POST stage, write serial ports to bios data area */
void BIOS_Post_register_comports() {
	unsigned int i;

	for (i=0;i < 9;i++) {
		if (serialports[i] != NULL && serial_baseaddr[i])
			BIOS_SetCOMPort(i,serial_baseaddr[i]); // This works only for ports COM1 to COM4. There is no space to store more addresses
	}
}

void ResolvePath(std::string& in);
class SERIALPORTS:public Module_base {
public:
	SERIALPORTS (Section * configuration):Module_base (configuration) {
		Section_prop *section = static_cast <Section_prop*>(configuration);

		// PC-98: COM1 is the built-in 8251 at ports 30h/32h, COM2 and COM3 the 8251s of the optional
		//       PC-9861K or PC-9801-101 extension board. The 16550 "2nd CCU" of later PC-9821 models is
		//       not emulated.
		if (IS_PC98_ARCH) {
			const std::string board = static_cast<Section_prop*>(control->GetSection("pc98"))->Get_string("pc-98 rs-232c board");
			if (board == "pc-9861k") pc98_rs232c_board = PC98_RS232C_BOARD_9861K;
			else if (board == "pc-9801-101") pc98_rs232c_board = PC98_RS232C_BOARD_9801_101;
			else pc98_rs232c_board = PC98_RS232C_BOARD_NONE;
			PC98_RS232C_Install();
		}
		// without an extension board only COM1 exists
		const uint8_t port_count = IS_PC98_ARCH ? ((pc98_rs232c_board != PC98_RS232C_BOARD_NONE) ? 3 : 1) : 9;

#if C_MODEM
		const Prop_path *pbFilename = section->Get_path("phonebookfile");
		std::string path=pbFilename->realpath;
		ResolvePath(path);
		MODEM_ReadPhonebook(path);
#endif

		char s_property[] = "serialx"; 
		for(uint8_t i = 0; i < port_count; i++) {
			// get the configuration property
			s_property[6] = '1' + i;
			Prop_multival* p = section->Get_multival(s_property);
			std::string type = p->GetSection()->Get_string("type");
			CommandLine cmd(nullptr, p->GetSection()->Get_string("parameters"));
			CommandLine tmp(nullptr, p->GetSection()->Get_string("parameters"), CommandLine::either, true);
			double multiplier = 1;
			std::string str;
			bool squote = false;
			// single quotes to quote string?
			if(cmd.FindStringBegin("squote",str,false)) {
				squote = true;
				cmd=tmp;
			}

			if(cmd.FindStringBegin("multiplier:",str,false)) {
				multiplier = atof(str.c_str());
				if (multiplier < 1) multiplier = 1;
				if (multiplier > 1000000) multiplier = 1000000;
			}

			// detect the type
			if (type=="dummy") {
				serialports[i] = new CSerialDummy (i, &cmd);
				serialports[i]->serialType = SERIAL_TYPE_DUMMY;
				serialports[i]->baud_multiplier = multiplier;
				cmd.GetStringRemain(serialports[i]->commandLineString);
			}
			else if (type=="log") {
				serialports[i] = new CSerialLog (i, &cmd);
				serialports[i]->serialType = SERIAL_TYPE_LOG;
				serialports[i]->baud_multiplier = multiplier;
				cmd.GetStringRemain(serialports[i]->commandLineString);
			}
			else if (type=="file") {
				serialports[i] = new CSerialFile (i, &cmd, squote);
				serialports[i]->serialType = SERIAL_TYPE_FILE;
				serialports[i]->baud_multiplier = multiplier;
				cmd.GetStringRemain(serialports[i]->commandLineString);
			}
			else if (type=="serialmouse") {
				serialports[i] = new CSerialMouse (i, &cmd);
				serialports[i]->serialType = SERIAL_TYPE_MOUSE;
				serialports[i]->baud_multiplier = multiplier;
				cmd.GetStringRemain(serialports[i]->commandLineString);
				serialMouseEmulated = true;
			}
#if C_DIRECTSERIAL
			else if (type=="directserial") {
				serialports[i] = new CDirectSerial (i, &cmd);
				serialports[i]->serialType = SERIAL_TYPE_DIRECT_SERIAL;
				serialports[i]->baud_multiplier = multiplier;
				cmd.GetStringRemain(serialports[i]->commandLineString);
				if (!serialports[i]->InstallationSuccessful)  {
					// serial port name was wrong or already in use
					delete serialports[i];
					serialports[i] = NULL;
				}
			}
#endif
#if C_MODEM
			else if(type=="modem") {
				serialports[i] = new CSerialModem (i, &cmd);
				serialports[i]->serialType = SERIAL_TYPE_MODEM;
				serialports[i]->baud_multiplier = multiplier;
				cmd.GetStringRemain(serialports[i]->commandLineString);
				if (!serialports[i]->InstallationSuccessful)  {
					delete serialports[i];
					serialports[i] = NULL;
				}
			}
			else if(type=="nullmodem") {
				serialports[i] = new CNullModem (i, &cmd);
				serialports[i]->serialType = SERIAL_TYPE_NULL_MODEM;
				serialports[i]->baud_multiplier = multiplier;
				cmd.GetStringRemain(serialports[i]->commandLineString);
				if (!serialports[i]->InstallationSuccessful)  {
					delete serialports[i];
					serialports[i] = NULL;
				}
			}
#endif
			else if(type=="disabled") {
				serialports[i] = NULL;
			} else {
				serialports[i] = NULL;
				LOG_MSG("Invalid type for serial%d",(int)i+1);
			}
			if (IS_PC98_ARCH && i > 0) {
				CommandLine board(nullptr, p->GetSection()->Get_string("parameters"));
				PC98_RS232C_InstallBoard(i,&board);
			}
		} // for 1-9
	}

	~SERIALPORTS () {
		for (Bitu i = 0; i < 9; i++)
			if (serialports[i]) {
				delete serialports[i];
				serialports[i] = nullptr;
			}
#if C_MODEM
		MODEM_ClearPhonebook();
#endif
	}
};

static SERIALPORTS *testSerialPortsBaseclass;

static const char *serialTypes[SERIAL_TYPE_COUNT] = {
	"disabled",
	"dummy",
	"log",
	"file",
	"serialmouse",
#if C_DIRECTSERIAL
	"directserial",
#endif
#if C_MODEM
	"modem",
	"nullmodem"
#endif
};

class SERIAL : public Program {
public:
	void Run() override;
private:
	void showPort(int port);
};

void SERIAL::showPort(int port) {
	if (serialports[port] != nullptr) {
		WriteOut("COM%d: %s %s\n", port + 1, serialTypes[serialports[port]->serialType], serialports[port]->commandLineString.c_str());
	} else {
		WriteOut("COM%d: %s %s\n", port + 1, serialTypes[SERIAL_TYPE_DISABLED], "");
	}
}

void SERIAL::Run()
{
	if (!testSerialPortsBaseclass) return;
	if (cmd->FindExist("-?", false) || cmd->FindExist("/?", false)) {
		WriteOut("Views or changes the serial port settings.\n\nSERIAL [port] [type] [option]\n\n"
				" port   Serial port number (between 1 and 9).\n type   Type of the serial port, including:\n        ");
		for (int x=0; x<SERIAL_TYPE_COUNT; x++) {
			WriteOut("%s", serialTypes[x]);
			if (x<SERIAL_TYPE_COUNT-1) WriteOut(", ");
		}
		WriteOut("\n option Serial options, if any (see [serial] section of the configuration).\n");
		return;
	}
	// Select COM mode.
	if (cmd->GetCount() == 1) {
		int port = -1;
		cmd->FindCommand(1, temp_line);
		try {
			port = stoi(temp_line);
		} catch (...) {
		}
		if (port >= 1 && port <= 9) {
			showPort(port-1);
			return;
		}
		if (port < 1 || port > 9) {
			WriteOut(MSG_Get("PROGRAM_PORT_INVALID_NUMBER"));
			return;
		}
	} if (cmd->GetCount() >= 2) {
		// Which COM did they want to change?
		int port = -1;
		cmd->FindCommand(1, temp_line);
		try {
			port = stoi(temp_line);
		} catch (...) {
		}
		if (port < 1 || port > 9) {
			WriteOut(MSG_Get("PROGRAM_PORT_INVALID_NUMBER"));
			return;
		}
		// PC-98: COM1, and COM2/COM3 with an RS-232C extension board
		if (IS_PC98_ARCH && port > ((pc98_rs232c_board != PC98_RS232C_BOARD_NONE) ? 3 : 1)) {
			WriteOut("COM%d does not exist: PC-98 mode has COM1, and COM2/COM3 with \"pc-98 rs-232c board\".\n",port);
			return;
		}
		// Which mode do they want?
		int mode = -1;
		cmd->FindCommand(2, temp_line);
		for (int x=0; x<SERIAL_TYPE_COUNT; x++) {
			if (!strcasecmp(temp_line.c_str(), serialTypes[x])) {
				mode = x;
				break;
			}
		}
		if (mode < 0) {
			// No idea what they asked for.
			WriteOut("Type must be one of the following:\n");
			for (int x=0; x<SERIAL_TYPE_COUNT; x++)
				WriteOut("  %s\n", serialTypes[x]);
			return;
		}
		// Build command line, if any.
		int i = 3;
		std::string commandLineString = "";
		while (cmd->FindCommand(i++, temp_line)) {
			commandLineString.append(temp_line);
			commandLineString.append(" ");
		}
		CommandLine cmd("SERIAL.COM",commandLineString.c_str());
		CommandLine tmp("SERIAL.COM",commandLineString.c_str(), CommandLine::either, true);
		std::string str;
		bool squote = false;
		double baud_multiplier = 1;
		// single quotes to quote string?
		if(cmd.FindStringBegin("squote",str,false)) {
			squote = true;
			cmd=tmp;
		}
		// Remove existing port.
		if (serialports[port-1]) {
			baud_multiplier = serialports[port-1]->baud_multiplier;
			if (baud_multiplier < 1) baud_multiplier = 1;
			DOS_PSP curpsp(dos.psp());
			if (dos.psp()!=curpsp.GetParent()) {
				char name[5];
				sprintf(name, "COM%d", port);
				curpsp.CloseFile(name);
			}
			delete serialports[port-1];
			serialports[port-1] = NULL;
		}
		// multiplier update?
		if(cmd.FindStringBegin("multiplier:",str,false)) {
			baud_multiplier = atof(str.c_str());
			if (baud_multiplier < 1) baud_multiplier = 1;
			if (baud_multiplier > 1000000) baud_multiplier = 1000000;
		}
		// Recreate the port with the new mode.
		switch (mode) {
			case SERIAL_TYPE_DISABLED:
				serialports[port-1] = NULL;
				break;
			case SERIAL_TYPE_DUMMY:
				serialports[port-1] = new CSerialDummy(port-1, &cmd);
				break;
			case SERIAL_TYPE_LOG:
				serialports[port-1] = new CSerialLog(port-1, &cmd);
				break;
			case SERIAL_TYPE_FILE:
				serialports[port-1] = new CSerialFile(port-1, &cmd, squote);
				break;
			case SERIAL_TYPE_MOUSE:
				serialports[port-1] = new CSerialMouse(port-1, &cmd);
				serialMouseEmulated = true;
				break;
#if C_DIRECTSERIAL
			case SERIAL_TYPE_DIRECT_SERIAL:
				serialports[port-1] = new CDirectSerial(port-1, &cmd);
				if (!serialports[port-1]->InstallationSuccessful) {
					delete serialports[port-1];
					serialports[port-1] = NULL;
				}
				break;
#endif
#if C_MODEM
			case SERIAL_TYPE_MODEM:
				serialports[port-1] = new CSerialModem(port-1, &cmd);
				if (!serialports[port-1]->InstallationSuccessful) {
					delete serialports[port-1];
					serialports[port-1] = NULL;
				}
				break;
			case SERIAL_TYPE_NULL_MODEM:
				serialports[port-1] = new CNullModem(port-1, &cmd);
				if (!serialports[port-1]->InstallationSuccessful) {
					delete serialports[port-1];
					serialports[port-1] = NULL;
				}
				break;
#endif
		}
		if (serialports[port-1] != NULL) {
			serialports[port-1]->registerDOSDevice();
			serialports[port-1]->serialType = (SerialTypesE)mode;
			serialports[port-1]->commandLineString = commandLineString;
			serialports[port-1]->baud_multiplier = baud_multiplier;
			if (IS_PC98_ARCH) PC98_RS232C_PortReplaced((unsigned int)(port-1),&cmd);
		}
		showPort(port-1);
		return;
	}
	// Show current serial port configurations.
	for (int x=0; x<9; x++) showPort(x);
}

void SERIAL_ProgramStart(Program **make)
{
	*make = new SERIAL;
}

void runSerial(const char *str) {
	SERIAL serial;
	serial.cmd=new CommandLine("SERIAL", str);
	serial.Run();
}

void SERIAL_Destroy (Section * sec) {
    (void)sec;//UNUSED
	if (testSerialPortsBaseclass) {
		LOG(LOG_MISC,LOG_DEBUG)("Deleting serial port base class");
		delete testSerialPortsBaseclass;
		testSerialPortsBaseclass = NULL;
	}
}

void SERIAL_OnPowerOn (Section * sec) {
    (void)sec;//UNUSED
	// should never happen
	LOG(LOG_MISC,LOG_DEBUG)("Reinitializing serial emulation");
	if (testSerialPortsBaseclass) delete testSerialPortsBaseclass;
	testSerialPortsBaseclass = new SERIALPORTS (control->GetSection("serial"));
}

void SERIAL_OnDOSKernelInit (Section * sec) {
    (void)sec;//UNUSED
	unsigned int i;

	LOG(LOG_MISC,LOG_DEBUG)("DOS kernel initializing, creating COMx devices");

	for (i=0;i < 9;i++) {
		if (serialports[i] != NULL)
			serialports[i]->registerDOSDevice();
	}
}

void SERIAL_OnDOSKernelExit (Section * sec) {
    (void)sec;//UNUSED
	unsigned int i;

	for (i=0;i < 9;i++) {
		if (serialports[i] != NULL)
			serialports[i]->unregisterDOSDevice();
	}
}

void SERIAL_OnReset (Section * sec) {
    (void)sec;//UNUSED
	unsigned int i;

	// FIXME: Unregister/destroy the DOS devices, but consider that the DOS kernel at reset is gone.
	for (i=0;i < 9;i++) {
		if (serialports[i] != NULL)
			serialports[i]->unregisterDOSDevice();
	}
}

void SERIAL_Init () {
	LOG(LOG_MISC,LOG_DEBUG)("Initializing serial port emulation");

	AddExitFunction(AddExitFunctionFuncPair(SERIAL_Destroy),true);

    /* PC-98 too: COM1 is the 8251 RS-232C there */
    AddVMEventFunction(VM_EVENT_POWERON,AddVMEventFunctionFuncPair(SERIAL_OnPowerOn));
    AddVMEventFunction(VM_EVENT_RESET,AddVMEventFunctionFuncPair(SERIAL_OnReset));
    AddVMEventFunction(VM_EVENT_DOS_EXIT_BEGIN,AddVMEventFunctionFuncPair(SERIAL_OnDOSKernelExit));
    AddVMEventFunction(VM_EVENT_DOS_INIT_KERNEL_READY,AddVMEventFunctionFuncPair(SERIAL_OnDOSKernelInit));
}

// save state support
void *Serial_EventHandler_PIC_Event = (void*)((uintptr_t)Serial_EventHandler);

void CSerial::SaveState(std::ostream& stream) {
	const uint8_t regs[] = {
		(uint8_t)baud_divider, (uint8_t)(baud_divider >> 8u), IER, ISR, LCR, LSR, SPR, FCR, waiting_interrupts, loopback_data,
		(uint8_t)errors_in_fifo, (uint8_t)rx_interrupt_threshold
	};
	const bool bits[] = {
		irq_active, sync_guardtime, dtr, rts, op1, op2, loopback, d_cts, d_dsr, d_ri, d_cd, cts, dsr, ri, cd
	};
	stream.write(reinterpret_cast<const char*>(regs),sizeof(regs));
	for (const bool b : bits) stream.put(b ? 1 : 0);
	rxfifo->SaveState(stream);
	txfifo->SaveState(stream);
	errorfifo->SaveState(stream);
}

void CSerial::LoadState(std::istream& stream) {
	/* the lines of the device that is connected now */
	const bool now_cts = cts, now_dsr = dsr, now_ri = ri, now_cd = cd;
	uint8_t div[2] = { 0, 0 }, errors = 0, threshold = 0;
	uint8_t *const regs[] = {
		&div[0], &div[1], &IER, &ISR, &LCR, &LSR, &SPR, &FCR, &waiting_interrupts, &loopback_data, &errors, &threshold
	};
	bool *const bits[] = {
		&irq_active, &sync_guardtime, &dtr, &rts, &op1, &op2, &loopback, &d_cts, &d_dsr, &d_ri, &d_cd, &cts, &dsr, &ri, &cd
	};
	for (uint8_t *r : regs) *r = (uint8_t)stream.get();
	for (bool *b : bits) *b = stream.get() == 1;
	baud_divider = (uint16_t)(div[0] | (div[1] << 8u));
	errors_in_fifo = errors;
	rx_interrupt_threshold = threshold;
	rxfifo->LoadState(stream);
	txfifo->LoadState(stream);
	errorfifo->LoadState(stream);

	changeLineProperties();
	setBreak(!loopback && (LCR & LCR_BREAK_MASK) != 0);
	setRTSDTR(!loopback && rts,!loopback && dtr);
	/* the guest gets an interrupt for those that are different */
	setCTS(now_cts);
	setDSR(now_dsr);
	setRI(now_ri);
	setCD(now_cd);
}

/* The registers of the serial ports, without which a loaded guest has no interrupts from them and the wrong baud rate. The
 * name puts it after "Pic", which has the events and the interrupt lines. The ports of a PC-98 are in "PC98_RS232C". */
namespace {
class SerializeSerial : public SerializeGlobalPOD {
public:
	SerializeSerial() : SerializeGlobalPOD("Serial") {}

	bool optional() const override { return true; }

private:
	static const uint8_t version = 1;

	void getBytes(std::ostream& stream) override {
		SerializeGlobalPOD::getBytes(stream);
		const uint8_t v = version;
		WRITE_POD(&v,v);
		for (CSerial *port : serialports) {
			std::ostringstream regs;
			if (!IS_PC98_ARCH && port != NULL) port->SaveState(regs);
			const std::string b = regs.str();
			const uint8_t len = (uint8_t)b.size();	/* 0: there is no such port */
			WRITE_POD(&len,len);
			stream.write(b.data(),(std::streamsize)b.size());
		}
	}

	void setBytes(std::istream& stream) override {
		SerializeGlobalPOD::setBytes(stream);
		uint8_t v = 0;
		READ_POD(&v,v);
		if (v != version) {
			LOG_MSG("Serial: save state version %u not supported, the registers of the ports are not loaded",(unsigned int)v);
			return;
		}
		for (CSerial *port : serialports) {
			uint8_t len = 0;
			READ_POD(&len,len);
			if (len == 0) continue;
			std::string b(len,'\0');
			stream.read(&b[0],len);
			if (!stream) return;
			std::istringstream regs(b);
			if (!IS_PC98_ARCH && port != NULL) port->LoadState(regs);
		}
	}
} dummy_serial;
}
