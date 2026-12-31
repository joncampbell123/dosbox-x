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


#ifndef DOSBOX_CALLBACK_H
#define DOSBOX_CALLBACK_H

#include "mem.h"

typedef Bitu (*CallBack_Handler)(void);
extern CallBack_Handler CallBack_Handlers[];

enum { CB_RETN,CB_RETF,CB_RETF8,CB_IRET,CB_IRETD,CB_IRET_STI,CB_IRET_EOI_PIC1,
		CB_IRQ0,CB_IRQ1,CB_IRQ1_BREAK,CB_IRQ9,CB_IRQ12,CB_IRQ12_RET,CB_MOUSE,
		CB_INT28,CB_INT29,CB_INT16,CB_HOOKABLE,CB_TDE_IRET,CB_IPXESR,CB_IPXESR_RET,
		CB_INT21,CB_INT13,CB_VESA_WAIT,CB_VESA_PM,CB_IRET_EOI_PIC2,CB_CPM,
        CB_RETF_STI,CB_RETF_CLI,CB_INT6F_ATOK,CB_IRQ13};

/* NTS: Cannot make runtime configurable, because CB_MAX is used to define an array */
#define CB_MAX		128U
#define CB_SIZE		32U

/* we can make THESE configurable though! */
//#define CB_SEG	0xF000
//#define CB_SOFFSET	0x1000
extern uint16_t CB_SEG,CB_SOFFSET;

enum {	
	CBRET_NONE=0,CBRET_STOP=1
};

extern uint8_t lastint;

/* The callback instruction is FE 38 imm16 (GRP 4 /7, not a valid instruction on real hardware),
 * optionally prefixed by INT3 (CC) so that a hardware virtualization CPU core can catch it as #BP.
 * The encoding is chosen when the callback instructions are written at startup or reset, and
 * cannot change while they exist in guest memory. Code that writes a callback instruction must
 * use the CALLBACK_WriteInstr functions and lay out the code around it by the returned length. */
extern bool CALLBACK_Int3Prefix;

/* Set CALLBACK_Int3Prefix from the configuration. Done once, by CALLBACK_Init() or by whatever
 * needs to know it before that (the CPU core selection does) */
void CALLBACK_ChooseInt3Prefix(void);

static INLINE Bitu CALLBACK_InstrLength(void) {
	return CALLBACK_Int3Prefix ? 5u : 4u;
}

/* Write a callback instruction, return its length */
Bitu CALLBACK_WriteInstr(PhysPt addr,Bitu callback);
Bitu CALLBACK_WriteInstrLinear(LinearPt addr,Bitu callback);
Bitu CALLBACK_WriteInstrToBuffer(uint8_t *buf,Bitu callback);

/* For the emulated CPU cores, on INT3 when CALLBACK_Int3Prefix is set: true if the bytes at
 * linear address next (just past the INT3) are FE 38, so that INT3 is the prefix of a callback
 * instruction and the core runs the callback (FE 38 imm16) instead of the interrupt */
bool CALLBACK_Int3PrefixFollows(LinearPt next);

/* The block of INT xx + callback stop instructions that follows the callback entries */
static INLINE Bitu CALLBACK_RealIntStubSize(void) {
	return 2u + CALLBACK_InstrLength();
}

/* True where cs:ip is where the INT intnum of CALLBACK_RunRealInt returns to, the return
 * address an interrupt the emulator itself called finds on the stack */
static INLINE bool CALLBACK_RealIntReturn(uint8_t intnum,uint16_t cs,uint16_t ip) {
	return cs==CB_SEG && ip==CB_SOFFSET+CB_MAX*CB_SIZE+intnum*CALLBACK_RealIntStubSize()+2u;
}

static INLINE RealPt CALLBACK_RealPointer(Bitu callback) {
	return RealMake(CB_SEG,(uint16_t)(CB_SOFFSET+callback*CB_SIZE));
}
static INLINE PhysPt CALLBACK_PhysPointer(Bitu callback) {
	return PhysMake(CB_SEG,(uint16_t)(CB_SOFFSET+callback*CB_SIZE));
}

static inline PhysPt CALLBACK_GetBase(void) {
	return (PhysPt)(((PhysPt)CB_SEG << (PhysPt)4U) + (PhysPt)CB_SOFFSET);
}

uint8_t CALLBACK_Allocate();
uint8_t CALLBACK_AllocateLast();

void CALLBACK_Idle(void);
bool CALLBACK_IdleUntil(double endtime);
void CALLBACK_HaltFor(double ms);


void CALLBACK_RunRealInt(uint8_t intnum);
void CALLBACK_RunRealFar(uint16_t seg,uint16_t off);
void CALLBACK_RunRealFarInt(uint16_t seg,uint16_t off);
RealPt CALLBACK_FakeIOSectorReadStub(void);

bool CALLBACK_Setup(Bitu callback,CallBack_Handler handler,Bitu type,const char* descr);
Bitu CALLBACK_Setup(Bitu callback,CallBack_Handler handler,Bitu type,PhysPt addr,const char* descr);

void CALLBACK_SetDescription(Bitu nr, const char* descr);
const char* CALLBACK_GetDescription(Bitu nr);

void CALLBACK_SCF(bool val);
void CALLBACK_SZF(bool val);
void CALLBACK_SIF(bool val);

extern Bitu call_priv_io;


class CALLBACK_HandlerObject{
private:
	bool installed = false;
	Bitu m_callback = 0; // NULL
	enum {NONE,SETUP,SETUPAT} m_type = NONE;
    struct {	
		RealPt old_vector;
		uint8_t interrupt;
		bool installed;
	} vectorhandler;
public:
	CALLBACK_HandlerObject() {
		vectorhandler.installed=false;
	}
	~CALLBACK_HandlerObject();

	//Install and allocate a callback.
	void Install(CallBack_Handler handler,Bitu type,const char* description);
	void Install(CallBack_Handler handler,Bitu type,PhysPt addr,const char* description);

	void Uninstall();

	//Only allocate a callback number
	void Allocate(CallBack_Handler handler,const char* description=nullptr);
	uint16_t Get_callback() {
		return (uint16_t)m_callback;
	}
	RealPt Get_RealPointer() {
		return CALLBACK_RealPointer(m_callback);
	}
	void Set_RealVec(uint8_t vec,bool reinstall=false);
};
#endif
