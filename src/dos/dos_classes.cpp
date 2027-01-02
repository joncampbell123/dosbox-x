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

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include "dos_inc.h"
#include "dosbox.h"
#include "drives.h"
#include "mem.h"

uint8_t sdriv[260], sattr[260], fattr;
char sname[260][LFN_NAMELENGTH+1],storect[CTBUF];
extern int lfn_filefind_handle;
extern bool forcelfn;
bool DOS_FindTemplateEdited(uint8_t drive, DOS_DTA & dta, const uint8_t * spattern);
bool isDBCSCP(), isKanji1(uint8_t chr), shiftjis_lead_byte(int c);

struct finddata {
       uint8_t attr;
       uint8_t fres1[19];
       uint32_t mtime;
       uint32_t mdate;
       uint32_t hsize;
       uint32_t size;
       uint8_t fres2[8];
       char lname[260];
       char sname[14];
} fd;

void DOS_ParamBlock::Clear(void) {
	memset(&exec,0,sizeof(exec));
	memset(&overlay,0,sizeof(overlay));
}

void DOS_ParamBlock::LoadData(void) {
	exec.envseg=(uint16_t)sGet(sExec,envseg);
	exec.cmdtail=sGet(sExec,cmdtail);
	exec.fcb1=sGet(sExec,fcb1);
	exec.fcb2=sGet(sExec,fcb2);
	exec.initsssp=sGet(sExec,initsssp);
	exec.initcsip=sGet(sExec,initcsip);
	overlay.loadseg=(uint16_t)sGet(sOverlay,loadseg);
	overlay.relocation=(uint16_t)sGet(sOverlay,relocation);
}

void DOS_ParamBlock::SaveData(void) {
	sSave(sExec,envseg,exec.envseg);
	sSave(sExec,cmdtail,exec.cmdtail);
	sSave(sExec,fcb1,exec.fcb1);
	sSave(sExec,fcb2,exec.fcb2);
	sSave(sExec,initsssp,exec.initsssp);
	sSave(sExec,initcsip,exec.initcsip);
}

extern int maxdrive;
static RealPt sft_primary = 0;			/* the primary SFT (in the List of Lists segment) */
static uint8_t sft_layout_major = 0xFF,sft_layout_minor = 0xFF;

void DOS_InfoBlock::SetLocation(uint16_t segment) {
	seg = segment;
	pt=PhysMake(seg,0);
	/* Clear the initial Block */
	for(uint8_t i=0;i<sizeof(sDIB);i++) mem_writeb(pt+i,0xff);
	for(uint8_t i=0;i<14;i++) mem_writeb(pt+i,0);
	
	sSave(sDIB,regCXfrom5e,(uint16_t)0);
	sSave(sDIB,countLRUcache,(uint16_t)0);
	sSave(sDIB,countLRUopens,(uint16_t)0);

	sSave(sDIB,protFCBs,(uint16_t)0);
	sSave(sDIB,specialCodeSeg,(uint16_t)0);
	sSave(sDIB,joindedDrives,(uint8_t)0);
	sSave(sDIB,lastdrive,(uint8_t)maxdrive);//increase this if you add drives to cds-chain

	sSave(sDIB,diskInfoBuffer,RealMake(segment,offsetof(sDIB,diskBufferHeadPt)));
	sSave(sDIB,setverPtr,(uint32_t)0);

	sSave(sDIB,a20FixOfs,(uint16_t)0);
	sSave(sDIB,pspLastIfHMA,(uint16_t)0);
	sSave(sDIB,blockDevices,(uint8_t)0);
	
	sSave(sDIB,bootDrive,(uint8_t)0);
	sSave(sDIB,useDwordMov,(uint8_t)1);
	sSave(sDIB,extendedSize,(uint16_t)(MEM_TotalPages()*4-1024));
	sSave(sDIB,magicWord,(uint16_t)(dos.version.major >= 5 ? 1 : 0));	// 1 for dos5+, 0 before

	sSave(sDIB,sharingCount,(uint16_t)0);
	sSave(sDIB,sharingDelay,(uint16_t)0);
	sSave(sDIB,ptrCONinput,(uint16_t)0);			// no unread input available
	sSave(sDIB,maxSectorLength,(uint16_t)0x200);

	sSave(sDIB,dirtyDiskBuffers,(uint16_t)0);
	sSave(sDIB,lookaheadBufPt,(uint32_t)0);
	sSave(sDIB,lookaheadBufNumber,(uint16_t)0);
	sSave(sDIB,bufferLocation,(uint8_t)0);		// buffer in base memory, no workspace
	sSave(sDIB,workspaceBuffer,(uint32_t)0);

	sSave(sDIB,minMemForExec,(uint16_t)0);
	sSave(sDIB,memAllocScanStart,(uint16_t)DOS_MEM_START);
	sSave(sDIB,startOfUMBChain,(uint16_t)0xffff);
	sSave(sDIB,chainingUMB,(uint8_t)0);

	sSave(sDIB,nulNextDriver,(uint32_t)0xffffffff);
	sSave(sDIB,nulAttributes,(uint16_t)0x8004);
	sSave(sDIB,nulStrategy,(uint16_t)0x0000);
	sSave(sDIB,nulInterrupt,(uint16_t)0x0000);
	sSave(sDIB,nulString[0],(uint8_t)0x4e);
	sSave(sDIB,nulString[1],(uint8_t)0x55);
	sSave(sDIB,nulString[2],(uint8_t)0x4c);
	sSave(sDIB,nulString[3],(uint8_t)0x20);
	sSave(sDIB,nulString[4],(uint8_t)0x20);
	sSave(sDIB,nulString[5],(uint8_t)0x20);
	sSave(sDIB,nulString[6],(uint8_t)0x20);
	sSave(sDIB,nulString[7],(uint8_t)0x20);

	/* Create a fake SFT, so programs think there are 100 file handles.
	 * NTS: The INFO block is only given 0x20 paragraphs (0x200 = 512 bytes) which is only enough for a 5-entry SFT table,
	 *      however that's what MS-DOS does anyway. For any value of FILES you specify, the first SFT is 5 entries and the
	 *      second table is N - 5 entries. Maybe this is why MS-DOS doesn't let you specify a number below, I think, 6? in
	 *      FILES= under CONFIG.SYS.
	 *
	 *      The table must be 5, or else it extends into other DOS kernel structures and memory corruption might happen. */
	if (DOS_FILES < 6) E_Exit("[dos] files= setting is too small");

	/* Secondary table */
	unsigned int tbl2_seg = DOS_GetMemory((SftHeaderSize+(SftEntrySize*(DOS_FILES-5))+0xFu)/16u,"SFT secondary table");

	uint16_t sftOffset=0xCC; /* this offset is fixed according to MS-DOS 5.0, MS-DOS 6.22, Windows 95, etc. */

	/* zero out the table */
	for (unsigned int i=sftOffset;i < 0x200;i++) real_writeb(segment,i,0);

	sSave(sDIB,firstFileTable,RealMake(segment,sftOffset));
	real_writed(segment,sftOffset+0x00,RealMake(tbl2_seg,0));	//Next File Table
	real_writew(segment,sftOffset+0x04,5);				//File Table supports 5 files

	if ((sftOffset+SftHeaderSize+(5*SftEntrySize)) > 0x200) E_Exit("Primary SFT is too big");

	/* zero out the table */
	for (unsigned int i=0;i < (SftHeaderSize+(SftEntrySize*(DOS_FILES-5)));i++) real_writeb(tbl2_seg,i,0);
	real_writed(tbl2_seg,0x00,0xFFFFFFFFu);
	real_writew(tbl2_seg,0x04,DOS_FILES-5);

	sft_primary = RealMake(segment,sftOffset);
	sft_layout_major = sft_layout_minor = 0xFF;
	DOS_LayoutSFT();
}

/* The SFT entry layout of the reported DOS version (see dos_inc.h) */
unsigned int DOS_SftEntrySize(void) {
	if (dos.version.major < 3) return 0x28;
	if (dos.version.major == 3) return dos.version.minor < 10 ? 0x38 : 0x35;
	return SftEntrySize;
}

unsigned int DOS_SftNameOffset(void) {
	if (dos.version.major < 3) return 0x04;
	if (dos.version.major == 3 && dos.version.minor < 10) return 0x21;
	return 0x20;
}

/* Windows 3.1 appears to REP SCAS for "CON" in the SFT tables and it will claim that your
 * version of MS-DOS is unsupported if it doesn't see it 3 times in the SFT. Why 3?
 * Well, think about it: CON for STDIN, CON for STDOUT, and CON for STDERR. Of course, right?
 *
 * Windows 1.x KERNEL goes further: it follows the stdout handle of the program through the JFT to its SFT
 * entry, with the entry size and name offset of the DOS version, and sends INT 21h output of a windowed
 * DOS program to the window only if that entry is named CON. So the names are written where the reported
 * DOS version has them (the first entries of the primary table: CON, CON, CON, AUX, PRN, as MS-DOS has
 * them according to the Ralph Brown Interrupt List), and again when the reported version changes. */
void DOS_LayoutSFT(void) {
	if (sft_primary == 0) return;
	if (sft_layout_major == dos.version.major && sft_layout_minor == dos.version.minor) return;
	sft_layout_major = dos.version.major;
	sft_layout_minor = dos.version.minor;

	static const char *names[5] = { "CON        ", "CON        ", "CON        ", "AUX        ", "PRN        " };
	const unsigned int esize = DOS_SftEntrySize(),nofs = DOS_SftNameOffset();
	const PhysPt base = Real2Phys(sft_primary) + SftHeaderSize;

	/* clear the entries of the largest layout, then write the names in this one */
	for (unsigned int i=0;i < 5u*SftEntrySize;i++) mem_writeb(base+i,0);
	for (unsigned int e=0;e < 5;e++)
		for (unsigned int c=0;c < 11;c++)
			mem_writeb(base+e*esize+nofs+c,(uint8_t)names[e][c]);
}

uint16_t DOS_InfoBlock::GetFirstMCB(void) {
	return (uint16_t)sGet(sDIB,firstMCB);
}

void DOS_InfoBlock::SetFirstMCB(uint16_t _firstmcb) {
	sSave(sDIB,firstMCB,_firstmcb); //c2woody
}

void DOS_InfoBlock::SetBuffers(uint16_t x,uint16_t y) {
	sSave(sDIB,buffers_x,x);
	sSave(sDIB,buffers_y,y);
}

void DOS_InfoBlock::SetCurDirStruct(uint32_t _curdirstruct) {
	sSave(sDIB,curDirStructure,_curdirstruct);
}

void DOS_InfoBlock::SetFCBTable(uint32_t _fcbtable) {
	sSave(sDIB,fcbTable,_fcbtable);
}

void DOS_InfoBlock::SetDeviceChainStart(uint32_t _devchain) {
	sSave(sDIB,nulNextDriver,_devchain);
}

void DOS_InfoBlock::SetDiskBufferHeadPt(uint32_t _dbheadpt) {
	sSave(sDIB,diskBufferHeadPt,_dbheadpt);
}

uint16_t DOS_InfoBlock::GetStartOfUMBChain(void) {
	return (uint16_t)sGet(sDIB,startOfUMBChain);
}

void DOS_InfoBlock::SetStartOfUMBChain(uint16_t _umbstartseg) {
	sSave(sDIB,startOfUMBChain,_umbstartseg);
}

uint8_t DOS_InfoBlock::GetUMBChainState(void) {
	return (uint8_t)sGet(sDIB,chainingUMB);
}

void DOS_InfoBlock::SetUMBChainState(uint8_t _umbchaining) {
	sSave(sDIB,chainingUMB,_umbchaining);
}

void DOS_InfoBlock::SetBlockDevices(uint8_t _count) {
	sSave(sDIB,blockDevices,_count);
}

void DOS_InfoBlock::SetFirstDPB(uint32_t _first_dpb) {
    sSave(sDIB,firstDPB,_first_dpb);
}

RealPt DOS_InfoBlock::GetPointer(void) {
	return RealMake(seg,offsetof(sDIB,firstDPB));
}

uint32_t DOS_InfoBlock::GetDeviceChain(void) {
	return sGet(sDIB,nulNextDriver);
}

uint32_t DOS_InfoBlock::GetStartOfDeviceChain(void) {
	return RealMake(seg,offsetof(sDIB,nulNextDriver));
}

/* program Segment prefix */

uint16_t DOS_PSP::rootpsp = 0;

#define CPM_MAX_SEG_SIZE	0xfffu

extern unsigned char cpm_compat_mode;

void DOS_PSP::MakeNew(uint16_t mem_size) {
	/* get previous */
//	DOS_PSP prevpsp(dos.psp());
	/* Clear it first */
	uint16_t i;
	for (i=0;i<sizeof(sPSP);i++) mem_writeb(pt+i,0);
	// Set size
	sSave(sPSP,next_seg,(unsigned int)seg+mem_size);
    /* cpm_entry is an alias for the int 30 vector (0:c0 = c:0); the offset is also the maximum program size */
    if (cpm_compat_mode == CPM_COMPAT_MSDOS2) { /* MS-DOS 2.x behavior, where offset is the memory size (for some reason) */
	    /* far call opcode */
        sSave(sPSP,far_call,0x9a);
        /* and where to call to */
        if (mem_size>CPM_MAX_SEG_SIZE) mem_size=CPM_MAX_SEG_SIZE;
        mem_size-=0x10;
        sSave(sPSP,cpm_entry,RealMake(0xc-mem_size,mem_size<<4));
    }
    else if (cpm_compat_mode == CPM_COMPAT_MSDOS5) { /* MS-DOS 5.x behavior, for whatever reason */
	    /* far call opcode */
        sSave(sPSP,far_call,0x9a);
        /* and where to call to.
         * if 64KB or more, call far to F01D:FEF0.
         * else, call far to 0000:00C0.
         * don't ask me why MS-DOS 5.0 does this, ask Microsoft. */
        if (mem_size >= CPM_MAX_SEG_SIZE)
            sSave(sPSP,cpm_entry,RealMake(0xF01D,0xFEF0));
        else
            sSave(sPSP,cpm_entry,RealMake(0x0000,0x00C0));
    }
    else if (cpm_compat_mode == CPM_COMPAT_DIRECT) {
        /* direct and to the point, though impossible to hook INT 21h without patching all PSP segments
         * which is probably why Microsoft never did this in the DOS kernel. Choosing this method
         * removes the need for the copy of INT 30h in the HMA area, and therefore opens up all 64KB of
         * HMA if you want. */
        uint32_t DOS_Get_CPM_entry_direct(void);

	    /* far call opcode */
        sSave(sPSP,far_call,0x9a);
        /* and where to call to */
        sSave(sPSP,cpm_entry,DOS_Get_CPM_entry_direct());
    }
    else { /* off */
        /* stick an INT 20h in there to make calling the CP/M entry point an immediate exit */
        /* this is NOT default, but an option for users who are absolutely certain no CP/M code is going to run in their DOS box. */
        sSave(sPSP,far_call,0xCD);      // INT 20h + NOP NOP NOP
        sSave(sPSP,cpm_entry,0x90909020);
    }
	/* Standard blocks,int 20  and int21 retf */
	sSave(sPSP,exit[0],0xcd);
	sSave(sPSP,exit[1],0x20);
	sSave(sPSP,service[0],0xcd);
	sSave(sPSP,service[1],0x21);
	sSave(sPSP,service[2],0xcb);
	/* psp and psp-parent */
	sSave(sPSP,psp_parent,dos.psp());
	sSave(sPSP,prev_psp,0xffffffff);
	sSave(sPSP,dos_version,0x0005);
	/* terminate 22,break 23,critical error 24 address stored */
	SaveVectors();

	/* FCBs are filled with 0 */
	// ....
	/* Init file pointer and max_files */
	sSave(sPSP,file_table,RealMake(seg,offsetof(sPSP,files)));
	sSave(sPSP,max_files,20);
	for (uint16_t ct=0;ct<20;ct++) SetFileHandle(ct,0xff);

	/* User Stack pointer */
//	if (prevpsp.GetSegment()!=0) sSave(sPSP,stack,prevpsp.GetStack());

	if (rootpsp==0) rootpsp = seg;
}

uint8_t DOS_PSP::GetFileHandle(uint16_t index) {
	if (index>=sGet(sPSP,max_files)) return 0xff;
	PhysPt files=Real2Phys(sGet(sPSP,file_table));
	return mem_readb(files+index);
}

void DOS_PSP::SetFileHandle(uint16_t index, uint8_t handle) {
	if (index<sGet(sPSP,max_files)) {
		PhysPt files=Real2Phys(sGet(sPSP,file_table));
		mem_writeb(files+index,handle);
	}
}

uint16_t DOS_PSP::FindFreeFileEntry(void) {
	PhysPt files=Real2Phys(sGet(sPSP,file_table));
	for (uint16_t i=0;i<sGet(sPSP,max_files);i++) {
		if (mem_readb(files+i)==0xff) return i;
	}	
	return 0xff;
}

uint16_t DOS_PSP::FindEntryByHandle(uint8_t handle) {
	PhysPt files=Real2Phys(sGet(sPSP,file_table));
	for (uint16_t i=0;i<sGet(sPSP,max_files);i++) {
		if (mem_readb(files+i)==handle) return i;
	}	
	return 0xFF;
}

void DOS_PSP::CopyFileTable(DOS_PSP* srcpsp,bool createchildpsp) {
	/* Copy file table from calling process */
	for (uint16_t i=0;i<20;i++) {
		uint8_t handle = srcpsp->GetFileHandle(i);
		if(createchildpsp)
		{	//copy obeying not inherit flag.(but don't duplicate them)
			bool allowCopy = true;//(handle==0) || ((handle>0) && (FindEntryByHandle(handle)==0xff));
			if((handle<DOS_FILES) && Files[handle] && !(Files[handle]->flags & DOS_NOT_INHERIT) && allowCopy)
			{   
				Files[handle]->AddRef();
				SetFileHandle(i,handle);
			}
			else
			{
				SetFileHandle(i,0xff);
			}
		}
		else
		{	//normal copy so don't mind the inheritance
			SetFileHandle(i,handle);
		}
	}
}

void DOS_PSP::CloseFile(const char *name) {
	// FIXME: This code assumes dos.psp() == this PSP segment
	for (uint16_t i=0;i<sGet(sPSP,max_files);i++) {
		uint32_t handle = RealHandle(i);
		if (handle<DOS_FILES && Files[handle] && !strcmp(Files[handle]->name, name)) {
			DOS_CloseFile(i);
			return;
		}
	}
}

void DOS_PSP::CloseFiles(void) {
	// FIXME: This code assumes dos.psp() == this PSP segment
	for (uint16_t i=0;i<sGet(sPSP,max_files);i++)
		DOS_CloseFile(i);
}

void DOS_PSP::SaveVectors(void) {
	/* Save interrupt 22,23,24 */
	sSave(sPSP,int_22,RealGetVec(0x22));
	sSave(sPSP,int_23,RealGetVec(0x23));
	sSave(sPSP,int_24,RealGetVec(0x24));
}

void DOS_PSP::RestoreVectors(void) {
	/* Restore interrupt 22,23,24 */
	RealSetVec(0x22,sGet(sPSP,int_22));
	RealSetVec(0x23,sGet(sPSP,int_23));
	RealSetVec(0x24,sGet(sPSP,int_24));
}

void DOS_PSP::SetCommandTail(RealPt src) {
	if (src) {	// valid source
        MEM_BlockCopy(pt+offsetof(sPSP,cmdtail),Real2Phys(src),CTBUF+1);
	} else {	// empty
		sSave(sPSP,cmdtail.count,0x00);
		mem_writeb(pt+offsetof(sPSP,cmdtail.buffer),0x0d);
	}
}

void DOS_PSP::StoreCommandTail() {
	int len=(int)mem_strlen(pt+offsetof(sPSP,cmdtail.buffer));
	MEM_StrCopy(pt+offsetof(sPSP,cmdtail.buffer),storect,len>CTBUF?CTBUF:len);
}

void DOS_PSP::RestoreCommandTail() {
	mem_writeb(pt+offsetof(sPSP,cmdtail.count),strlen(storect)>0?(uint8_t)(strlen(storect)-1):0);
	MEM_BlockWrite(pt+offsetof(sPSP,cmdtail.buffer),storect,strlen(storect));
}

void DOS_PSP::SetFCB1(RealPt src) {
	if (src) MEM_BlockCopy(PhysMake(seg,offsetof(sPSP,fcb1)),Real2Phys(src),16);
}

void DOS_PSP::SetFCB2(RealPt src) {
	if (src) MEM_BlockCopy(PhysMake(seg,offsetof(sPSP,fcb2)),Real2Phys(src),16);
}

// This replicates the behavior found in the MS-DOS 4.0 source code on GitHub
uint16_t DOS_PSP::SetNumFiles(uint16_t fileNum) {
	fileNum = std::max<uint16_t>(fileNum, 20);

	const uint16_t curNum = sGet(sPSP, max_files);
	if (fileNum == curNum) return DOSERR_NONE;
    else if (fileNum == 0xffff) return DOSERR_FUNCTION_NUMBER_INVALID;

	const auto oldTable = sGet(sPSP,file_table);
	const auto pspTable = RealMake(seg,offsetof(sPSP, files));
	const auto oldPhys = Real2Phys(oldTable);

	if (fileNum < curNum) {
		for (uint16_t i=fileNum; i < curNum; i++)
			if (mem_readb(oldPhys+i) != 0xff) return DOSERR_TOO_MANY_OPEN_FILES;
	}

	RealPt newTable;
	if (fileNum == 20) {
		newTable = pspTable;
	} else {
		uint16_t newseg = 0, paras = (uint16_t)(((uint32_t)fileNum+15)>>4);
		if (!DOS_AllocateMemory(&newseg, &paras)) return DOSERR_INSUFFICIENT_MEMORY;
		newTable = RealMake(newseg, 0);
	}

	const auto newPhys = Real2Phys(newTable);
	const auto copyNum = std::min(fileNum, curNum);
	for (uint16_t i=0; i<copyNum; i++) mem_writeb(newPhys+i, mem_readb(oldPhys+i));
	for (uint16_t i=copyNum; i<fileNum; i++) mem_writeb(newPhys+i, 0xff);

	sSave(sPSP, file_table, newTable);
	sSave(sPSP, max_files, fileNum);

	if (oldTable != pspTable) DOS_FreeMemory(RealSeg(oldTable));
	return DOSERR_NONE;
}

static bool DBCS_LeadByte(uint8_t c) {
	return (IS_PC98_ARCH && shiftjis_lead_byte(c)) || (isDBCSCP() && isKanji1(c));
}

/* One field of the search template as MS-DOS writes it: in upper case, and a '*' and all that
 * follows it turned into '?' up to the end of the field. */
static void DTA_FieldAsDOS(uint8_t * field,unsigned int len) {
	for (unsigned int i=0;i<len;i++) {
		if (field[i]=='*') {
			memset(field+i,'?',len-i);
			return;
		}
		if (DBCS_LeadByte(field[i])) i++;
		else if (field[i]>='a' && field[i]<='z') field[i]-=32;
	}
}

/* MS-DOS compares the template with the directory entries byte for byte, a '?' matching any,
 * and no entry holds a zero, a small letter or a '*'. */
static bool DTA_TemplateCanMatch(const uint8_t * field,unsigned int len) {
	bool trail=false;
	for (unsigned int i=0;i<len;i++) {
		if (field[i]==0) return false;
		if (trail) trail=false;
		else if (DBCS_LeadByte(field[i])) trail=true;
		else if ((field[i]>='a' && field[i]<='z') || field[i]=='*') return false;
	}
	return true;
}

void DOS_DTA::SetupSearch(uint8_t _sdrive,uint8_t _sattr,const char * pattern) {
	unsigned int i;

	if (lfn_filefind_handle<LFN_FILEFIND_NONE || forcelfn) {
		sdriv[lfn_filefind_handle]=_sdrive;
		sattr[lfn_filefind_handle]=_sattr;
		for (i=0;i<LFN_NAMELENGTH;i++) {
			if (pattern[i]==0) break;
				sname[lfn_filefind_handle][i]=pattern[i];
		}
		while (i<=LFN_NAMELENGTH) sname[lfn_filefind_handle][i++]=0;
	}
	/* The search of a long name handle is whole in the arrays above. INT 21h AX=714Eh returns
	 * its data at ES:DI and has no business in the DTA, where an AH=4Eh search may be going on. */
	if (lfn_filefind_handle<LFN_FILEFIND_MAX) return;

	/* Without long names the template is the one MS-DOS keeps: eight characters of name and
	 * three of extension, each field padded with spaces. With long names on it is the pattern
	 * as typed, padded with zeros: a space is then a character of the name. */
	uint8_t tmpl[11];
	memset(tmpl,uselfn ? 0 : ' ',sizeof(tmpl));

	/* MS-DOS counts the drive from 1 here (A: is 1) */
	sSave(sDTA,sdrive,(uint8_t)(_sdrive+1u));
	sSave(sDTA,sattr,_sattr);
    const char* find_ext;
    find_ext=strchr(pattern,'.');
    if (find_ext) {
        Bitu size=(Bitu)(find_ext-pattern);
		if (size>8) size=8;
		memcpy(tmpl,pattern,size);
		find_ext++;
		memcpy(tmpl+8,find_ext,(strlen(find_ext)>3) ? 3 : strlen(find_ext));
	} else {
		memcpy(tmpl,pattern,(strlen(pattern) > 8) ? 8 : strlen(pattern));
	}
	if (!uselfn) {
		DTA_FieldAsDOS(tmpl,8);
		DTA_FieldAsDOS(tmpl+8,3);
	}
	MEM_BlockWrite(pt+offsetof(sDTA,spname),tmpl,sizeof(tmpl));
	wroteTemplate=true;
}

void DOS_DTA::SetResult(const char * _name, const char * _lname, uint32_t _size,uint32_t _hsize,uint16_t _date,uint16_t _time,uint8_t _attr) {
	fd.size=_size;
	fd.hsize=_hsize;
	fd.mdate=_date;
	fd.mtime=_time;
	fd.attr=_attr;
	strcpy(fd.lname,_lname);
	strcpy(fd.sname,_name);
	if (!strcmp(fd.lname,fd.sname)) fd.sname[0]=0;
	if (lfn_filefind_handle>=LFN_FILEFIND_MAX) {
		/* MS-DOS lays the entry's eight name bytes down first and writes the dot, the extension
		 * and the zero over them, so a short name leaves spaces after its zero up to byte 8 */
		size_t len=strlen(_name)+1;
		MEM_BlockWrite(pt+offsetof(sDTA,name),(void *)_name,len);
		for (size_t i=len;i<8;i++) mem_writeb(pt+offsetof(sDTA,name)+i,' ');
		sSave(sDTA,size,_size);
		sSave(sDTA,date,_date);
		sSave(sDTA,time,_time);
		sSave(sDTA,attr,_attr);
	}
}


void DOS_DTA::GetResult(char * _name, char * _lname,uint32_t & _size,uint32_t & _hsize,uint16_t & _date,uint16_t & _time,uint8_t & _attr) {
	strcpy(_lname,fd.lname);
	if (fd.sname[0]!=0) strcpy(_name,fd.sname);
	else if (strlen(fd.lname)<DOS_NAMELENGTH_ASCII) strcpy(_name,fd.lname);
	_size = fd.size;
	_hsize = fd.hsize;
	_date = fd.mdate;
	_time = fd.mtime;
	_attr = fd.attr;
	if (lfn_filefind_handle>=LFN_FILEFIND_MAX) {
		MEM_BlockRead(pt+offsetof(sDTA,name),_name,DOS_NAMELENGTH_ASCII);
		_size=sGet(sDTA,size);
		_date=(uint16_t)sGet(sDTA,date);
		_time=(uint16_t)sGet(sDTA,time);
		_attr=(uint8_t)sGet(sDTA,attr);
	}
}

#define	FIND_DATA_SIZE	(4+8+8+8+8+8+260+14)
void set_dword(char *buff, uint32_t data);

int DOS_DTA::GetFindData(int fmt, char * fdstr, int *c) {
	memset(fdstr, 0, FIND_DATA_SIZE);
	set_dword(fdstr, fd.attr);
	if(fmt == 1) {
		set_dword(&fdstr[20], ((uint32_t)fd.mdate << 16) | fd.mtime);
	} else {
		struct tm ftm = {0};
		ftm.tm_year = ((fd.mdate >> 9) & 0x7f) + 80;
		ftm.tm_mon = ((fd.mdate >> 5) & 0x0f) - 1;
		ftm.tm_mday = (fd.mdate & 0x1f);
		ftm.tm_hour = (fd.mtime >> 11) & 0x1f;
		ftm.tm_min = (fd.mtime >> 5) & 0x3f;
		ftm.tm_sec = (fd.mtime & 0x1f) * 2;
		ftm.tm_isdst = -1;
		// 116444736000000000LL = FILETIME 1970/01/01 00:00:00
		long long ff = 116444736000000000LL + (long long)mktime(&ftm) * 10000000LL;
		set_dword(&fdstr[20], (uint32_t)ff);
		set_dword(&fdstr[24], (uint32_t)(ff >> 32));
	}
	set_dword(&fdstr[28], fd.hsize);
	set_dword(&fdstr[32], fd.size);
	strcpy(&fdstr[44], fd.lname);
	strcpy(&fdstr[304], fd.sname);
	if (!strcmp(fd.sname,"?")&&strlen(fd.lname))
		*c=2;
	else
		*c=!strchr(fd.sname,'?')&&strchr(fd.lname,'?')?1:0;
	return FIND_DATA_SIZE;
}

uint8_t DOS_DTA::GetSearchDrive(void) {
	return lfn_filefind_handle>=LFN_FILEFIND_MAX?(uint8_t)(sGet(sDTA,sdrive)-1u):sdriv[lfn_filefind_handle];
}

uint8_t DOS_DTA::GetAttr(void) {
	return lfn_filefind_handle>=LFN_FILEFIND_MAX?(uint8_t)sGet(sDTA,sattr):sattr[lfn_filefind_handle];
}

void DOS_DTA::GetSearchParams(uint8_t & attr,char * pattern, bool lfn) {
    if (lfn||(uselfn&&lfn_filefind_handle<LFN_FILEFIND_NONE)) {
		attr=sattr[lfn_filefind_handle];
        memcpy(pattern,sname[lfn_filefind_handle],LFN_NAMELENGTH);
        pattern[LFN_NAMELENGTH]=0;
    } else {
		attr=(uint8_t)sGet(sDTA,sattr);
        uint8_t temp[11];
        MEM_BlockRead(pt+offsetof(sDTA,spname),temp,11);
        for (int i=0;i<13;i++) pattern[i]=0;
        /* A template a program wrote over the one its FindFirst left is read as MS-DOS reads
         * it, with long names on as without them */
        const bool edited = uselfn && !wroteTemplate &&
            DOS_FindTemplateEdited((uint8_t)(sGet(sDTA,sdrive)-1u),*this,temp);
        if (uselfn && !edited && (wroteTemplate || memchr(temp,0,sizeof(temp))!=NULL)) {
            /* As SetupSearch writes it with long names on: padded with zeros. A template
             * that fills both fields holds no zero and reads the same as one a program wrote
             * MS-DOS's way, so it is taken as written here only by the FindFirst that wrote it. */
            memcpy(pattern,temp,8);
            pattern[strlen(pattern)]='.';
            memcpy(&pattern[strlen(pattern)],&temp[8],3);
            return;
        }
        /* MS-DOS's form: what SetupSearch writes without long names, and what a program
         * writes there before AH=4Fh in either mode */
        if ((!uselfn || edited) && (!DTA_TemplateCanMatch(temp,8) || !DTA_TemplateCanMatch(temp+8,3))) {
            /* A name no file and no label has */
            pattern[0]='/';
            return;
        }
        /* The spaces that pad a field are not part of the name. A template of spaces alone
         * stays as it is: it matches no file, and only a label that is blank. */
        unsigned int name=8,ext=3;
        if (memcmp(temp,"           ",sizeof(temp))) {
            while (name>0 && temp[name-1]==' ') name--;
            while (ext>0 && temp[8+ext-1]==' ') ext--;
        }
        memcpy(pattern,temp,name);
        pattern[name]='.';
        memcpy(&pattern[name+1],&temp[8],ext);
    }
}

DOS_FCB::DOS_FCB(uint16_t seg,uint16_t off,bool allow_extended) { 
	SetPt(seg,off); 
	real_pt=pt;
	if (allow_extended) {
		if (sGet(sFCB,drive)==0xff) {
			pt+=7;
			extended=true;
		}
	}
}

bool DOS_FCB::Extended(void) {
	return extended;
}

void DOS_FCB::Create(bool _extended) {
	uint8_t fill;
	if (_extended) fill=33+7;
	else fill=33;
	uint8_t i;
	for (i=0;i<fill;i++) mem_writeb(real_pt+i,0);
	pt=real_pt;
	if (_extended) {
		mem_writeb(real_pt,0xff);
		pt+=7;
		extended=true;
	} else extended=false;
}

void DOS_FCB::SetName(uint8_t _drive, const char* _fname, const char* _ext) {
	sSave(sFCB,drive,_drive);
	MEM_BlockWrite(pt+offsetof(sFCB,filename),_fname,8);
	MEM_BlockWrite(pt+offsetof(sFCB,ext),_ext,3);
}

void DOS_FCB::SetSizeDateTime(uint32_t _size,uint16_t _date,uint16_t _time) {
	sSave(sFCB,filesize,_size);
	sSave(sFCB,date,_date);
	sSave(sFCB,time,_time);
}

void DOS_FCB::GetSizeDateTime(uint32_t & _size,uint16_t & _date,uint16_t & _time) {
	_size=sGet(sFCB,filesize);
	_date=(uint16_t)sGet(sFCB,date);
	_time=(uint16_t)sGet(sFCB,time);
}

void DOS_FCB::GetRecord(uint16_t & _cur_block,uint8_t & _cur_rec) {
	_cur_block=(uint16_t)sGet(sFCB,cur_block);
	_cur_rec=(uint8_t)sGet(sFCB,cur_rec);

}

void DOS_FCB::SetRecord(uint16_t _cur_block,uint8_t _cur_rec) {
	sSave(sFCB,cur_block,_cur_block);
	sSave(sFCB,cur_rec,_cur_rec);
}

void DOS_FCB::GetSeqData(uint8_t & _fhandle,uint16_t & _rec_size) {
	_fhandle=(uint8_t)sGet(sFCB,file_handle);
	_rec_size=(uint16_t)sGet(sFCB,rec_size);
}

void DOS_FCB::SetSeqData(uint8_t _fhandle,uint16_t _rec_size) {
	sSave(sFCB,file_handle,_fhandle);
	sSave(sFCB,rec_size,_rec_size);
}

void DOS_FCB::GetRandom(uint32_t & _random) {
	_random=sGet(sFCB,rndm);
}

void DOS_FCB::SetRandom(uint32_t _random) {
	sSave(sFCB,rndm,_random);
}

void DOS_FCB::ClearBlockRecsize(void) {
	sSave(sFCB,cur_block,0);
	sSave(sFCB,rec_size,0);
}

void DOS_FCB::FileOpen(uint8_t _fhandle) {
	sSave(sFCB,drive,GetDrive()+1u);
	sSave(sFCB,file_handle,_fhandle);
	sSave(sFCB,cur_block,0u);
	sSave(sFCB,rec_size,128u);
//	sSave(sFCB,rndm,0); // breaks Jewels of darkness. 
	uint32_t size = 0;
	Files[_fhandle]->Seek(&size,DOS_SEEK_END);
	sSave(sFCB,filesize,size);
	size = 0;
	Files[_fhandle]->Seek(&size,DOS_SEEK_SET);
	sSave(sFCB,time,Files[_fhandle]->time);
	sSave(sFCB,date,Files[_fhandle]->date);
}

bool DOS_FCB::Valid() {
	//Very simple check for Oubliette
	if(sGet(sFCB,filename[0]) == 0 && sGet(sFCB,file_handle) == 0) return false;
	return true;
}

void DOS_FCB::FileClose(uint8_t & _fhandle) {
	_fhandle=(uint8_t)sGet(sFCB,file_handle);
	sSave(sFCB,file_handle,0xff);
}

uint8_t DOS_FCB::GetDrive(void) {
	uint8_t drive=(uint8_t)sGet(sFCB,drive);
	if (!drive) return  DOS_GetDefaultDrive();
	else return drive-1;
}

void DOS_FCB::GetVolumeName(char * fillname) {
	MEM_BlockRead(pt+offsetof(sFCB,filename),&fillname[0],8);
	MEM_BlockRead(pt+offsetof(sFCB,ext),&fillname[8],3);
    fillname[11]=0;
}

void DOS_FCB::GetName(char * fillname) {
	fillname[0]=GetDrive()+'A';
	fillname[1]=':';
	MEM_BlockRead(pt+offsetof(sFCB,filename),&fillname[2],8);
	fillname[10]='.';
	MEM_BlockRead(pt+offsetof(sFCB,ext),&fillname[11],3);
	fillname[14]=0;
}

void DOS_FCB::GetAttr(uint8_t& attr) {
	if(extended) attr=mem_readb(pt - 1);
}

void DOS_FCB::SetAttr(uint8_t attr) {
	if(extended) mem_writeb(pt - 1,attr);
}

/* Where MS-DOS keeps the search of INT 21h AH=11h and 12h: in the program's FCB. What follows
 * the drive in a DTA's search bytes goes behind the FCB's own drive byte, and the drive
 * searched, counted from 1 as the DTA counts it, behind that. An FCB with no drive there holds
 * no search. */
void DOS_FCB::SetSearch(const uint8_t * search) {
	uint8_t state[DOS_DTA::SEARCH_SIZE-1];
	memcpy(state,search+1,sizeof(state));
	/* With long names on the template is padded with zeros; an FCB's name is padded with spaces */
	for (unsigned int i=0;i<11;i++) if (!state[i]) state[i]=' ';
	MEM_BlockWrite(pt+1,state,sizeof(state));
	mem_writeb(pt+DOS_DTA::SEARCH_SIZE,search[0]);
}

bool DOS_FCB::GetSearch(uint8_t * search) {
	search[0]=mem_readb(pt+DOS_DTA::SEARCH_SIZE);
	if (!search[0]) return false;
	MEM_BlockRead(pt+1,search+1,DOS_DTA::SEARCH_SIZE-1);
	return true;
}

void DOS_FCB::SetResult(uint32_t size,uint16_t date,uint16_t time,uint8_t attr) {
	mem_writed(pt + 0x1d,size);
	mem_writew(pt + 0x19,date);
	mem_writew(pt + 0x17,time);
	mem_writeb(pt + 0x0c,attr);
}

void DOS_SDA::Init() {
	/* Clear */
	for(uint8_t i=0;i<sizeof(sSDA);i++) mem_writeb(pt+i,0x00);
	sSave(sSDA,drive_crit_error,0xff);   
}
