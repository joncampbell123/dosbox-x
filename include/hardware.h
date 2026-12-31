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

#pragma once

#include <stdio.h> // for FILE*, for OpenCaptureFile()

class Section;
enum OPL_Mode {
	OPL_none,OPL_opl2,OPL_dualopl2,OPL_opl3,OPL_opl3gold,OPL_hardware,OPL_hardwareCMS,OPL_esfm
};
#define CAPTURE_WAVE	0x01
#define CAPTURE_OPL		0x02
#define CAPTURE_MIDI	0x04
#define CAPTURE_IMAGE	0x08
#define CAPTURE_VIDEO	0x10
#define CAPTURE_MULTITRACK_WAVE 0x20 /* like CAPTURE_WAVE, but one AVI audio track per mixer channel for pro video production */
#define CAPTURE_RAWIMAGE	0x40
#define CAPTURE_NETWORK		0x80

extern Bitu CaptureState;

void OPL_Init(Section* sec,OPL_Mode oplmode);
void OPL_ShutDown(Section* sec);
void OPL_SetPorts(Bitu sbbase,Bitu fmbase);

void CMS_Init(Section* sec);
void CMS_ShutDown(Section* sec);

bool SB_Get_Address(Bitu& sbaddr, Bitu& sbirq, Bitu& sbdma);
unsigned int SB_GetPASType(void); /* 0=none 1=PAS 2=PAS Plus 3=PAS 16 */
bool TS_Get_Address(Bitu& tsaddr, Bitu& tsirq, Bitu& tsdma);

void GUS_AdLibWrite(Bitu port,uint8_t val);
uint8_t GUS_AdLibRead(Bitu port);
FILE * OpenCaptureFile(const char * type,const char * ext);

void CAPTURE_AddWave(uint32_t freq, uint32_t len, int16_t * data);
#define CAPTURE_FLAG_DBLW	0x1
#define CAPTURE_FLAG_DBLH	0x2
#define CAPTURE_FLAG_NOCHANGE   0x4
void CAPTURE_AddImage(Bitu width, Bitu height, Bitu bpp, Bitu pitch, Bitu flags, float fps, uint8_t * data, uint8_t * pal);
void CAPTURE_AddMidi(bool sysex, Bitu len, uint8_t * data);
void CAPTURE_VideoStart();
void CAPTURE_VideoStop();
