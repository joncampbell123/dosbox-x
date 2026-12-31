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
 *
 *  New commands & heavy improvements to existing commands by the DOSBox-X Team
 *  With major works from joncampbell123, Wengier, and rderooy
 *  AUTOTYPE command Copyright (C) 2020 the DOSBox Staging Team
 *  FLAGSAVE command Copyright PogoMan361 and Wengier
 *  SERIAL command Copyright sduensin and Wengier
 */

#include "dosbox.h"
#include <stdlib.h>
#include <string.h>
#include <regex>
#include <ctype.h>
#include <math.h>
#include <algorithm>
#include <limits>
#include <string>
#include <vector>
#include <sys/stat.h>

#include "menudef.h"
#include "programs.h"
#include "support.h"
#include "drives.h"
#include "cross.h"
#include "regs.h"
#include "ide.h"
#include "scsi.h"
#include "ahci.h"
#include "usb.h"
#include "cpu.h"
#include "callback.h"
#include "cdrom.h"
#include "builtin.h"
#include "bios_disk.h"
#include "imagedisk_d88.h"
#include "imagedisk_eltorito.h"
#include "imagedisk_emptydrive.h"
#include "imagedisk_int13.h"
#include "imagedisk_nfd.h"
#include "imagedisk_teledisk.h"
#include "imagedisk_vfd.h"
#include "dos_system.h"
#include "dos_inc.h"
#include "bios.h"
#include "bitop.h"
#include "inout.h"
#include "dma.h"
#include "bios_disk.h"
#include "qcow2_disk.h"
#include "shell.h"
#include "setup.h"
#include "control.h"
#include <time.h>
#include "menu.h"
#include "render.h"
#include "mouse.h"
#include "eltorito.h"
#include "../ints/int10.h"
#include "../output/output_opengl.h"
#include "paging.h"

#if defined(OS2)
#define INCL DOSFILEMGR
#define INCL_DOSERRORS
#define INCL_WINWINDOWMGR
#define INCL_WINDIALOGS
#define INCL_WINERRORS
#define INCL_WINSTDFILE
#include "os2.h"

typedef char host_cnv_char_t;
host_cnv_char_t *CodePageGuestToHost(const char *s);
#endif
#if defined(_MSC_VER)
#include "../libs/tinyfiledialogs/tinyfiledialogs.h"
#elif !defined(HX_DOS)
#include "../libs/tinyfiledialogs/tinyfiledialogs.c"
#endif
#if defined(WIN32)
#ifndef C_ICONV
# define C_ICONV
# include "../misc/winiconv.c"
#endif
typedef wchar_t host_cnv_char_t;
host_cnv_char_t *CodePageGuestToHost(const char *s);
#if !defined(S_ISREG)
# define S_ISREG(x) ((x & S_IFREG) == S_IFREG)
#endif
#include <ShlObj.h>
#else
#include <libgen.h>
#endif
#ifdef C_ICONV
#include "iconvpp.hpp"
typedef char16_t test_char_t;
typedef std::basic_string<test_char_t> test_string;
typedef std::basic_string<char> test_char;
#endif
int freesizecap = 1;
int result_errorcode = 0;
char lastmount = 0;
bool Mouse_Drv=true;
bool Mouse_Vertical = false;
bool force_nocachedir = false;
bool lockmount = true;
bool wpcolon = true;
bool convertimg = true;
bool startcmd = false;
bool startwait = true;
bool startquiet = false;
bool starttranspath = false;
bool mountwarning = true;
bool qmount = false;
bool nowarn = false;
bool CodePageGuestToHostUTF8(char *d/*CROSS_LEN*/,const char *s/*CROSS_LEN*/) ;
bool CodePageHostToGuestUTF8(char *d/*CROSS_LEN*/,const char *s/*CROSS_LEN*/), CodePageHostToGuestUTF16(char *d/*CROSS_LEN*/,const uint16_t *s/*CROSS_LEN*/);
inline bool CodePageHostToGuestUTF16(char *d/*CROSS_LEN*/,const char16_t *s/*CROSS_LEN*/) {
    return CodePageHostToGuestUTF16(d, reinterpret_cast<const uint16_t *>(s));
}
extern bool systemmessagebox(char const * aTitle, char const * aMessage, char const * aDialogType, char const * aIconType, int aDefaultButton);
bool NE2K_HasDOSDriver(void);
extern bool addovl, addipx, addne2k, prepared, inshell, usecon, uao, loadlang, morelen, mountfro[26], mountiro[26], resetcolor, staycolors, printfont, notrycp, internal_program;
extern bool clear_screen(), OpenGL_using(void), DOS_SetAnsiAttr(uint8_t attr), isDBCSCP();
extern int lastcp, lastmsgcp, tryconvertcp, FileDirExistCP(const char *name), FileDirExistUTF8(std::string &localname, const char *name);
extern uint8_t DOS_GetAnsiAttr(void);
extern int toSetCodePage(DOS_Shell *shell, int newCP, int opt);
void runImgmountISO(const char drive,const std::vector<std::string> &paths,const bool replace);
void runImgmountISO(const std::string &dev_spec,const std::string &dev_spec_opts,const std::vector<std::string> &paths,const bool replace);
void MSG_Init(), JFONT_Init(), InitFontHandle(), ShutFontHandle(), DOSBox_SetSysMenu(), Load_Language(std::string name);
void DOS_EnableDriveMenu(char drv), GFX_SetTitle(int32_t cycles, int frameskip, Bits timing, bool paused), UpdateSDLDrawTexture();
void runBoot(const char *str), runMount(const char *str), runImgmount(const char *str), runRescan(const char *str), show_prompt(), ttf_reset(void);
void getdrivezpath(std::string &path, std::string const& dirname), drivezRegister(std::string const& path, std::string const& dir, bool usecp), UpdateDefaultPrinterFont(void);
std::string GetDOSBoxXPath(bool withexe=false);
FILE *testLoadLangFile(const char *fname);
bool CheckDBCSCP(int32_t codepage);
void ReadCharAttr(uint16_t col,uint16_t row,uint8_t page,uint16_t * result);
void WriteChar(uint16_t col,uint16_t row,uint8_t page,uint16_t chr,uint8_t attr,bool useattr);
std::string formatString(const char* format, ...);
const char* MSG_GetUTF8(const char* msg);
extern char char_yes, char_no;
extern bool int13_enable_48bitLBA;

#define MAXU32 0xffffffff
#include "zip.h"
#include "unzip.h"
#include "ioapi.h"
#include "zipcppstdbuf.h"

#if defined(WIN32)
#ifndef S_ISDIR
#define S_ISDIR(m) (((m)&S_IFMT)==S_IFDIR)
#endif
#endif

#if defined(RISCOS)
#include <unixlib/local.h>
#include <limits.h>
#endif

#if C_DEBUG
Bitu DEBUG_EnableDebugger(void);
#endif

/* Microsoft likes to make POSIX library functions less convenient and your code
 * less portable by nagging you to add a leading underscore to those functions. */
#if !defined(_MSC_VER)
#define _access access
#define _strdup strdup
#endif

#if !defined(OSFREE)
class MOUSE : public Program {
public:
    void Run(void) override;
};

void MOUSE::Run(void) {
    if (cmd->FindExist("/?",false) || cmd->FindExist("/h",false)) {
        WriteOut(MSG_Get("PROGRAM_MOUSE_HELP"));
        return;
    }
	if (!Mouse_Drv) {
        if (cmd->FindExist("/u",false))
            WriteOut(MSG_Get("PROGRAM_MOUSE_NOINSTALLED"));
        else {
            Mouse_Drv = true;
            mainMenu.get_item("dos_mouse_enable_int33").check(Mouse_Drv).refresh_item(mainMenu);
            WriteOut(MSG_Get("PROGRAM_MOUSE_INSTALL"));
            if (cmd->FindExist("/v",false)) {
                Mouse_Vertical = true;
                WriteOut(MSG_Get("PROGRAM_MOUSE_VERTICAL"));
            } else {
                Mouse_Vertical = false;
            }
            mainMenu.get_item("dos_mouse_y_axis_reverse").check(Mouse_Vertical).refresh_item(mainMenu);
        }
    }
	else {
        if (cmd->FindExist("/u",false)) {
            Mouse_Drv = false;
            mainMenu.get_item("dos_mouse_enable_int33").check(Mouse_Drv).refresh_item(mainMenu);
            WriteOut(MSG_Get("PROGRAM_MOUSE_UNINSTALL"));
        } else
            if (cmd->FindExist("/v",false)) {
                if(!Mouse_Vertical) {
                    Mouse_Vertical = true;
                    WriteOut(MSG_Get("PROGRAM_MOUSE_VERTICAL"));
                } else {
                    Mouse_Vertical = false;
                    WriteOut(MSG_Get("PROGRAM_MOUSE_VERTICAL_BACK"));
                }
                mainMenu.get_item("dos_mouse_y_axis_reverse").check(Mouse_Vertical).refresh_item(mainMenu);
            } else
                WriteOut(MSG_Get("PROGRAM_MOUSE_ERROR"));
	}
}

static void MOUSE_ProgramStart(Program * * make) {
    *make=new MOUSE;
}
#endif

void DetachFromBios(imageDisk* image) {
    if (image) {
        for (int index = 0; index < MAX_DISK_IMAGES; index++) {
            if (imageDiskList[index] == image) {
                if (index > 1) IDE_Hard_Disk_Detach(index);
                imageDiskList[index]->Release();
                imageDiskChange[index] = true;
                imageDiskList[index] = NULL;
            }
        }
    }
}

bool SwitchLanguage(int oldcp, int newcp, bool confirm) {
    auto iterold = langcp_map.find(lastmsgcp), iternew = langcp_map.find(newcp);
    std::string langold = iterold != langcp_map.end() ? iterold->second : "", langnew = iternew != langcp_map.end() ? iternew->second : "";
    if (loadlang && langnew.size() && strcasecmp(langold.c_str(), langnew.c_str())) {
        FILE *file = testLoadLangFile(langnew.c_str());
        if (file) {
            fclose(file);
            std::string msg = formatString(MSG_Get("PROGRAM_SWITCH_LANG"), newcp, langnew.c_str());
            if (!confirm || (CheckDBCSCP(oldcp) && !CheckDBCSCP(newcp)) || systemmessagebox("DOSBox-X language file", msg.c_str(), "yesno","question", 2)) {
                SetVal("dosbox", "language", langnew);
                Load_Language(langnew);
                lastmsgcp = newcp;
                return true; // Will load language file for the active codepage
            }
        }
    }
    return false;
}

extern std::string hidefiles, dosbox_title;
extern int swapInDisksSpecificDrive;
extern bool dos_kernel_disabled, clearline;
void MSCDEX_SetCDInterface(int intNr, int forceCD);
bool FDC_UnassignINT13Disk(unsigned char drv);
bool bootguest=false, use_quick_reboot=false;
int bootdrive=-1;
uint8_t ZDRIVE_NUM = 25;
std::string msgget;
static const char* UnmountHelper(char umount) {
    int i_drive;
    if (umount < '0' || umount > 3+'0')
        i_drive = toupper(umount) - 'A';
    else
        i_drive = umount - '0';

    if (i_drive >= DOS_DRIVES || i_drive < 0)
        return MSG_Get("PROGRAM_MOUNT_UMOUNT_NOT_MOUNTED");

    if (i_drive < MAX_DISK_IMAGES && Drives[i_drive] == NULL && imageDiskList[i_drive] == NULL)
        return MSG_Get("PROGRAM_MOUNT_UMOUNT_NOT_MOUNTED");

    if (i_drive >= MAX_DISK_IMAGES && Drives[i_drive] == NULL)
        return MSG_Get("PROGRAM_MOUNT_UMOUNT_NOT_MOUNTED");

    if (i_drive <= 1)
        FDC_UnassignINT13Disk(i_drive);

    /* A letter from C on is not the BIOS hard disk with the same index: that one may belong to another drive letter */
    const bool other_disk = i_drive >= 2 && isalpha((unsigned char)umount) && Drives[i_drive] != NULL;

    msgget=MSG_Get("PROGRAM_MOUNT_UMOUNT_SUCCESS");
    if (Drives[i_drive]) {
	const bool partitionMount = Drives[i_drive]->partitionMount;
        const fatDrive* drive = dynamic_cast<fatDrive*>(Drives[i_drive]);
        imageDisk* image = drive ? drive->loadedDisk : NULL;
        const isoDrive* cdrom = dynamic_cast<isoDrive*>(Drives[i_drive]);
        switch (DriveManager::UnmountDrive(i_drive)) {
            case 1: return MSG_Get("PROGRAM_MOUNT_UMOUNT_NO_VIRTUAL");
            case 2: return MSG_Get("MSCDEX_ERROR_MULTIPLE_CDROMS");
        }
        if (image && !partitionMount) DetachFromBios(image);
        if (cdrom) IDE_CDROM_Detach(i_drive);
        Drives[i_drive] = nullptr;
        DOS_EnableDriveMenu(i_drive+'A');
        mem_writeb(Real2Phys(dos.tables.mediaid)+(unsigned int)i_drive*dos.tables.dpb_size,0);
        if (i_drive == DOS_GetDefaultDrive())
            DOS_SetDrive(ZDRIVE_NUM);

#if !defined(OSFREE)
        if (cdrom)
            for (int drv=0; drv<2; drv++)
                if (Drives[drv]) {
                    fatDrive *fdp = dynamic_cast<fatDrive*>(Drives[drv]);
                    if (fdp&&fdp->opts.mounttype==1&&toupper(umount)==fdp->el.CDROM_drive) {
                        msgget+=UnmountHelper('A'+drv);
                        size_t found=msgget.rfind("%c");
                        if (found!=std::string::npos)
                            msgget.replace(found, 2, std::string(1, 'A'+drv));
                    }
                }
#endif
    }

    if (!other_disk && i_drive < MAX_DISK_IMAGES && imageDiskList[i_drive]) {
        imageDiskList[i_drive]->Release();
        imageDiskList[i_drive] = NULL;
    }
    if (swapInDisksSpecificDrive == i_drive) {
        for (size_t si=0;si < MAX_SWAPPABLE_DISKS;si++) {
            if (diskSwap[si] != NULL) {
                diskSwap[si]->Release();
                diskSwap[si] = NULL;
            }
        }
        swapInDisksSpecificDrive = -1;
    }

    return msgget.c_str();
}

void MountHelper(char drive, const char drive2[DOS_PATHLENGTH], std::string const& drive_type) {
	std::vector<std::string> options;
	DOS_Drive * newdrive;
	std::string temp_line;
	std::string str_size;
	uint16_t sizes[4];
	uint8_t mediaid=0;

	if(drive_type=="CDROM") {
		mediaid=0xF8;		/* Hard Disk */
        str_size="2048,1,65535,0";
	} else {
		if(drive_type=="FLOPPY") {
			mediaid=0xF0;			/* Floppy 1.44 media */
			str_size="512,1,2880,2880";	/* All space free */
		} else if(drive_type=="LOCAL") {
			mediaid=0xF8;
			str_size="512,32,0,0";
		}
	}

	char number[20]; const char * scan=str_size.c_str();
	Bitu index=0; Bitu count=0;
		while (*scan) {
			if (*scan==',') {
				number[index]=0;sizes[count++]=atoi(number);
				index=0;
			} else number[index++]=*scan;
			scan++;
		}
	number[index]=0; sizes[count++]=atoi(number);

	temp_line = drive2;
	if(temp_line.size() > 3 && temp_line[temp_line.size()-1]=='\\') temp_line.erase(temp_line.size()-1,1);
	if (temp_line[temp_line.size()-1]!=CROSS_FILESPLIT) temp_line+=CROSS_FILESPLIT;
	if (temp_line.size()>DRIVE_INFO_PATH_MAX) { // a drive's info line, which a saved state keeps, holds the path whole
		systemmessagebox(MSG_Get("ERROR"),formatString(MSG_Get("PROGRAM_MOUNT_ERROR_TOO_LONG"),temp_line.c_str()).c_str(),"ok","error", 1);
		return;
	}
	uint8_t bit8size=(uint8_t) sizes[1];

	if(drive_type=="CDROM") {
#if !defined(OSFREE)
		int num = -1;
		int error;

		int id, major, minor;
		DOSBox_CheckOS(id, major, minor);
		if ((id==VER_PLATFORM_WIN32_NT) && (major>5)) {
			// Vista/above
			MSCDEX_SetCDInterface(CDROM_USE_IOCTL_DX, num);
		} else {
			MSCDEX_SetCDInterface(CDROM_USE_IOCTL_DIO, num);
		}
		newdrive  = new cdromDrive(drive,temp_line.c_str(),sizes[0],bit8size,sizes[2],0,mediaid,error,options);
		std::string errmsg;
		switch (error) {
			case 0  :   errmsg=MSG_Get("MSCDEX_SUCCESS");                break;
			case 1  :   errmsg=MSG_Get("MSCDEX_ERROR_MULTIPLE_CDROMS");  break;
			case 2  :   errmsg=MSG_Get("MSCDEX_ERROR_NOT_SUPPORTED");    break;
			case 3  :   errmsg=MSG_Get("MSCDEX_ERROR_PATH");             break;
			case 4  :   errmsg=MSG_Get("MSCDEX_TOO_MANY_DRIVES");        break;
			case 5  :   errmsg=MSG_Get("MSCDEX_LIMITED_SUPPORT");        break;
			default :   errmsg=MSG_Get("MSCDEX_UNKNOWN_ERROR");          break;
		}
		if (error) {
			systemmessagebox(error==5? MSG_Get("WARNING"): MSG_Get("ERROR"),errmsg.c_str(),"ok","error", 1);
			if (error!=5) {
				delete newdrive;
				return;
			}
		}
#else
		return;
#endif
	} else {
        newdrive=new localDrive(temp_line.c_str(),sizes[0],bit8size,sizes[2],sizes[3],mediaid,options);
        newdrive->readonly = mountfro[drive-'A'];
    }

	if (!newdrive) E_Exit("DOS:Can't create drive");
	Drives[drive-'A']=newdrive;
	DOS_EnableDriveMenu(drive);
	mem_writeb(Real2Phys(dos.tables.mediaid)+(drive-'A')*dos.tables.dpb_size,mediaid);
	if(drive_type=="CDROM")
		LOG_MSG("GUI: Drive %c is mounted as CD-ROM",drive);
	else
		LOG_MSG("GUI: Drive %c is mounted as local directory",drive);
    if(drive == drive2[0] && strlen(drive2) == 3) {
        // automatic mount
    } else {
        if(drive_type=="CDROM") return;
        std::string label;
        label = drive;
        if(drive_type=="LOCAL")
            label += "_DRIVE";
        else
            label += "_FLOPPY";
        newdrive->SetLabel(label.c_str(),false,true);
    }
}

#if defined(WIN32)
# if !defined(OSFREE)
void MenuMountDrive(char drive, const char drive2[DOS_PATHLENGTH]) {
	std::vector<std::string> options;
	std::string str(1, drive);
	std::string drive_warn;
	if (Drives[drive-'A']) {
        drive_warn = formatString(MSG_Get("PROGRAM_ALREADY_MOUNTED"), str.c_str());
        systemmessagebox(MSG_Get("ERROR"),drive_warn.c_str(),"ok","error", 1);
		return;
	}
	if(control->SecureMode()) {
		systemmessagebox(MSG_Get("ERROR"),MSG_Get("PROGRAM_CONFIG_SECURE_DISALLOW"),"ok","error", 1);
		return;
	}
	DOS_Drive * newdrive;
	std::string temp_line;
	std::string str_size;
    std::string drive_type;
	uint16_t sizes[4];
	uint8_t mediaid;
	int type=GetDriveType(drive2);
	if(type==DRIVE_NO_ROOT_DIR) {
        std::string msg = formatString(MSG_Get("PROGRAM_DRIVE_NO_EXIST"), str.c_str());
        systemmessagebox(MSG_Get("ERROR"),msg.c_str(),"ok","error", 1);
		return;
	} else if(type==DRIVE_CDROM)
		drive_type = MSG_Get("DRIVE_TYPE_CDROM");
	else if(type==DRIVE_REMOVABLE)
		drive_type = drive=='A'||drive=='B'?MSG_Get("DRIVE_TYPE_FLOPPY"): MSG_Get("DRIVE_TYPE_REMOVABLE");
	else if(type==DRIVE_REMOTE)
		drive_type = MSG_Get("DRIVE_TYPE_NETWORK");
	else
		drive_type = MSG_Get("DRIVE_TYPE_HARD");
    drive_warn = formatString(MSG_Get("PROGRAM_DRIVE_WARN"), drive_type.c_str(),str.c_str());
	if (mountwarning && !systemmessagebox(MSG_Get("WARNING"),drive_warn.c_str(),"yesno","warning",1)) return;

	if(type==DRIVE_CDROM) {
		mediaid=0xF8;		/* Hard Disk */
        str_size="2048,1,65535,0";
	} else if(type==DRIVE_REMOVABLE && (drive=='A'||drive=='B')) {
		mediaid=0xF0;			/* Floppy 1.44 media */
		str_size="512,1,2880,2880";	/* All space free */
	} else {
		mediaid=0xF8;
		str_size="512,32,0,0";
	}

	char number[20]; const char * scan=str_size.c_str();
	Bitu index=0; Bitu count=0;
		while (*scan) {
			if (*scan==',') {
				number[index]=0;sizes[count++]=atoi(number);
				index=0;
			} else number[index++]=*scan;
			scan++;
		}
	number[index]=0; sizes[count++]=atoi(number);
	uint8_t bit8size=(uint8_t) sizes[1];

	temp_line = drive2;
	int error = 0, num = -1;
	if(type==DRIVE_CDROM) {
		int id, major, minor;
		DOSBox_CheckOS(id, major, minor);
		if ((id==VER_PLATFORM_WIN32_NT) && (major>5)) {
			// Vista/above
			MSCDEX_SetCDInterface(CDROM_USE_IOCTL_DX, num);
		} else {
			MSCDEX_SetCDInterface(CDROM_USE_IOCTL_DIO, num);
		}
		newdrive  = new cdromDrive(drive,temp_line.c_str(),sizes[0],bit8size,sizes[2],0,mediaid,error,options);
		std::string errmsg;
		switch (error) {
			case 0  :   errmsg=MSG_Get("MSCDEX_SUCCESS");                break;
			case 1  :   errmsg=MSG_Get("MSCDEX_ERROR_MULTIPLE_CDROMS");  break;
			case 2  :   errmsg=MSG_Get("MSCDEX_ERROR_NOT_SUPPORTED");    break;
			case 3  :   errmsg=MSG_Get("MSCDEX_ERROR_PATH");             break;
			case 4  :   errmsg=MSG_Get("MSCDEX_TOO_MANY_DRIVES");        break;
			case 5  :   errmsg=MSG_Get("MSCDEX_LIMITED_SUPPORT");        break;
			default :   errmsg=MSG_Get("MSCDEX_UNKNOWN_ERROR");          break;
		}
		if (error) {
			systemmessagebox(error==5? MSG_Get("WARNING") : MSG_Get("ERROR"),errmsg.c_str(),"ok",error==5?"warning":"error", 1);
			if (error!=5) {
				delete newdrive;
				return;
			}
		}
	} else {
        newdrive=new localDrive(temp_line.c_str(),sizes[0],bit8size,sizes[2],sizes[3],mediaid,options);
        newdrive->readonly = mountfro[drive-'A'];
    }

	if (!newdrive) E_Exit("DOS:Can't create drive");
	if(error && (type==DRIVE_CDROM)) return;
	Drives[drive-'A']=newdrive;
	DOS_EnableDriveMenu(drive);
	mem_writeb(Real2Phys(dos.tables.mediaid)+(drive-'A')*dos.tables.dpb_size,mediaid);
    if(type == DRIVE_CDROM) LOG_MSG("GUI: Drive %c is mounted as CD-ROM %c:\\", drive, drive);
    else LOG_MSG("GUI: Drive %c is mounted as local directory %c:\\", drive, drive);
    if(drive == drive2[0] && strlen(drive2) == 3) {
        // automatic mount
    } else {
        if(type == DRIVE_CDROM) return;
        std::string label;
        label = drive;
        if(type==DRIVE_REMOVABLE && (drive=='A'||drive=='B'))
            label += "_FLOPPY";
        else
            label += "_DRIVE";
        newdrive->SetLabel(label.c_str(),false,true);
    }
}
 #endif
#endif

std::string newstr="";

/* A word holding a space was quoted; DOS_MakeName packs an unquoted name's spaces
 * (DOS_PathPackName's rule), so the quotes are put back before the call. */
static std::string DOS_QuotedWord(const std::string& word) {
	if (word.empty() || word[0]=='"' || word.find(' ')==std::string::npos) return word;
	return "\"" + word + "\"";
}

std::string GetNewStr(const char *str) {
    newstr = str?std::string(str):"";
#if defined(WIN32)
    int flags = 0;
#ifdef WC_NO_BEST_FIT_CHARS
    flags |= WC_NO_BEST_FIT_CHARS;
#endif
    if (str&&dos.loaded_codepage!=437) {
        char *temp = NULL;
        wchar_t* wstr = NULL;
        int reqsize = MultiByteToWideChar(CP_UTF8, 0, str, (int)(strlen(str)+1), NULL, 0);
        if (reqsize>0 && (wstr = new wchar_t[reqsize]) && MultiByteToWideChar(CP_UTF8, 0, str, (int)(strlen(str)+1), wstr, reqsize)==reqsize) {
            reqsize = WideCharToMultiByte(dos.loaded_codepage==808?866:(dos.loaded_codepage==859?858:(dos.loaded_codepage==872?855:(dos.loaded_codepage==951?950:dos.loaded_codepage))), flags, wstr, -1, NULL, 0, "\x07", NULL);
            if (reqsize > 1 && (temp = new char[reqsize]) && WideCharToMultiByte(dos.loaded_codepage==808?866:(dos.loaded_codepage==859?858:(dos.loaded_codepage==872?855:(dos.loaded_codepage==951?950:dos.loaded_codepage))), flags, wstr, -1, (LPSTR)temp, reqsize, "\x07", NULL) == reqsize)
                newstr = std::string(temp);
        }
    }
#endif
    return newstr;
}

void MenuBrowseCDImage(char drive, int num) {
	if(control->SecureMode()) {
		systemmessagebox(MSG_Get("ERROR"),MSG_Get("PROGRAM_CONFIG_SECURE_DISALLOW"),"ok","error", 1);
		return;
	}

	if (Drives[drive-'A']&&!strncmp(Drives[drive-'A']->GetInfo(), "isoDrive ", 9)) {
#if !defined(HX_DOS)
		std::string drive_info = std::string(Drives[drive - 'A']->GetInfo() + 9);
		std::string drive_letter = dos_kernel_disabled ? std::to_string(num) : (std::string(1, drive) + ":");
		std::string drive_warn = formatString(MSG_Get("PROGRAM_CDDRIVE_WARN"), drive_letter.c_str(), drive_info.c_str());
		if (!systemmessagebox("Change CD Image",drive_warn.c_str(),"yesno","question", 1)) return;
#endif
	} else
		return;
#if !defined(HX_DOS)
	char CurrentDir[512];
	std::vector<std::string> options;
	char * Temp_CurrentDir = CurrentDir;
	getcwd(Temp_CurrentDir, 512);
	char const * lTheOpenFileName;
	std::string files="", fname="";
	const char *lFilterPatterns[] = {"*.iso","*.cue","*.bin","*.chd","*.mdf","*.mds","*.gog","*.ins","*.inst","*.ISO","*.CUE","*.BIN","*.CHD","*.MDF","*.MDS","*.GOG","*.INS","*.INST" };
	const char *lFilterDescription = "CD image files (*.iso, *.cue, *.bin, *.chd, *.mdf, *.mds, *.gog, *.ins, *.inst)";
	lTheOpenFileName = tinyfd_openFileDialog("Select a CD image file","", sizeof(lFilterPatterns) / sizeof(lFilterPatterns[0]),lFilterPatterns,lFilterDescription,0);
	bool isempty = std::string(Drives[drive - 'A']->GetInfo() + 9) == "empty";
	if (lTheOpenFileName) {
		isoDrive *cdrom = dynamic_cast<isoDrive*>(Drives[drive-'A']);
		DOS_Drive *newDrive = NULL;
		int error = -1;
		uint8_t mediaid = 0xF8;
		if (cdrom && dos_kernel_disabled) {
			cdrom->setFileName(lTheOpenFileName);
			if(isempty) {
				newDrive = new isoDrive(drive, lTheOpenFileName, mediaid, error, options);
				if(error) {
					delete newDrive;
					systemmessagebox(MSG_Get("ERROR"), MSG_Get("PROGRAM_CDMOUNT_ERROR"), "ok", "error", 1);
					chdir(Temp_CurrentDir);
					return;
				}
				delete cdrom;
				cdrom = dynamic_cast<isoDrive*>(newDrive);
				Drives[drive - 'A'] = cdrom;
			}
		} else {
			newDrive = new isoDrive(drive, lTheOpenFileName, mediaid, error, options);
			if (error) {
				delete newDrive;
				systemmessagebox(MSG_Get("ERROR"), MSG_Get("PROGRAM_CDMOUNT_ERROR"),"ok","error", 1);
				chdir( Temp_CurrentDir );
				return;
			}
			cdrom = dynamic_cast<isoDrive*>(newDrive);
			Drives[drive - 'A'] = cdrom;
		}
		if ((!isempty || !dos_kernel_disabled) && cdrom) DriveManager::ChangeDisk(drive-'A', cdrom);
	}
	chdir( Temp_CurrentDir );
#endif
}

void MenuBrowseFDImage(char drive, int num, int type) {
	if(control->SecureMode()) {
		systemmessagebox(MSG_Get("ERROR"),MSG_Get("PROGRAM_CONFIG_SECURE_DISALLOW"),"ok","error", 1);
		return;
	}

	if (type==-1 || (Drives[drive-'A'] && !strncmp(Drives[drive-'A']->GetInfo(), "fatDrive ", 9))) {
#if !defined(HX_DOS)
		std::string image = type==1||(type==-1&&dynamic_cast<imageDiskElToritoFloppy *>(imageDiskList[drive-'A'])!=NULL)?MSG_Get("ELTORITO_IMAGE"):(type==2||(type==-1&&dynamic_cast<imageDiskMemory *>(imageDiskList[drive-'A'])!=NULL)?MSG_Get("RAM_FLOPPY_IMAGE"):(type==-1?imageDiskList[drive-'A']->diskname.c_str():Drives[drive-'A']->GetInfo()+9));
		std::string drive_warn = formatString(MSG_Get("PROGRAM_FLOPPY_WARN"), (type == -1 ? std::string(1, drive - 'A' + '0') : (dos_kernel_disabled ? std::to_string(num) : std::string(1, drive) + ":")).c_str(), image.c_str());
		if (!systemmessagebox("Change floppy disk image",drive_warn.c_str(),"yesno","question", 1)) return;
#endif
	} else
		return;
#if !defined(HX_DOS)
	char CurrentDir[512];
	char * Temp_CurrentDir = CurrentDir;
	getcwd(Temp_CurrentDir, 512);
	char const * lTheOpenFileName;
	std::string files="", fname="";
	const char *lFilterPatterns[] = {"*.ima","*.img","*.xdf","*.fdi","*.hdm","*.nfd","*.d88","*.td0","*.IMA","*.IMG","*.XDF","*.FDI","*.HDM","*.NFD","*.D88","*.TD0"};
	const char *lFilterDescription = "Floppy image files (*.ima, *.img, *.xdf, *.fdi, *.hdm, *.nfd, *.d88, *.td0)";
	lTheOpenFileName = tinyfd_openFileDialog("Select a floppy image file","",sizeof(lFilterPatterns)/sizeof(lFilterPatterns[0]), lFilterPatterns, lFilterDescription, 0);

#if !defined(OSFREE)
	if (lTheOpenFileName) {
		//uint8_t mediaid = 0xF0; UNUSED
		std::vector<std::string> options;
		if (mountiro[drive-'A']) options.emplace_back("readonly");
		fatDrive *newDrive = new fatDrive(lTheOpenFileName, 0, 0, 0, 0, options);
		if (!newDrive->created_successfully) {
			systemmessagebox(MSG_Get("ERROR"),MSG_Get("PROGRAM_FLOPPYMOUNT_ERROR"), "ok", "error", 1);
			chdir( Temp_CurrentDir );
			return;
		}
		if (newDrive) {
			if (type>-1)
				DriveManager::ChangeDisk(drive-'A', newDrive);
			else if (newDrive->loadedDisk) {
				if (imageDiskList[drive-'A']) {
					imageDiskList[drive-'A']->Release();
					imageDiskList[drive-'A'] = newDrive->loadedDisk;
					//imageDiskList[drive-'A']->Addref();
					imageDiskChange[drive-'A'] = true;
				}
				if (swapInDisksSpecificDrive == drive-'A' && diskSwap[swapPosition]) {
					diskSwap[swapPosition]->Release();
					diskSwap[swapPosition] = newDrive->loadedDisk;
					diskSwap[swapPosition]->Addref();
				}
			}
		}
	}
	chdir( Temp_CurrentDir );
#endif
#endif
}

void MenuBrowseImageFile(char drive, bool arc, bool boot, bool multiple, const std::string &dev_spec, const std::string &dev_spec_opts) {
	std::string str(1, drive);
	std::string drive_warn;

	bool cdromreplace = false;
	bool cdrom = false;

	if (drive >= 0) {
		assert(drive >= 'A' && drive <= 'Z');

		if (Drives[drive-'A']&&!boot) {
			if (dynamic_cast<isoDrive*>(Drives[drive-'A'])) cdromreplace = true;
		}

		if (Drives[drive-'A']&&!boot&&!cdromreplace) {
			drive_warn= formatString(MSG_Get("PROGRAM_ALREADY_MOUNTED"), str.c_str());
			systemmessagebox(MSG_Get("ERROR"),drive_warn.c_str(),"ok","error", 1);
			return;
		}
	}
	else if (dev_spec == "ide") {
		str = dev_spec + ":" + dev_spec_opts;
		if (IDE_is_CDROM(dev_spec_opts)) cdromreplace = true;
	}
	else if (dev_spec == "scsi") {
		const int id = SCSI_ParseID(dev_spec_opts);
		str = dev_spec + ":" + dev_spec_opts;
		if (id >= 0 && IDE_is_CDROM(IDE_SCSI_INDEX(id),IDE_SCSI_SLAVE(id))) cdromreplace = true;
	}
	else if (dev_spec == "sata") {
		const int port = SATA_ParsePort(dev_spec_opts);
		str = dev_spec + ":" + dev_spec_opts;
		if (port >= 0 && IDE_is_CDROM(IDE_SATA_INDEX(port),false)) cdromreplace = true;
	}
	else if (dev_spec == "usb") {
		const int place = USB_ParsePort(dev_spec_opts);
		str = dev_spec + ":" + dev_spec_opts;
		if (place >= 0 && IDE_is_CDROM(IDE_USB_INDEX(place),false)) cdromreplace = true;
	}
	else {
		return;
	}

	if(control->SecureMode()) {
		systemmessagebox(MSG_Get("ERROR"),MSG_Get("PROGRAM_CONFIG_SECURE_DISALLOW"),"ok","error", 1);
		return;
	}
#if !defined(HX_DOS)
	char CurrentDir[512];
	char * Temp_CurrentDir = CurrentDir;
	getcwd(Temp_CurrentDir, 512);
	char const * lTheOpenFileName;
	std::vector<std::string> paths;
	std::string files="", fname="";
	if (arc) {
		const char *lFilterPatterns[] = {"*.zip","*.7z","*.ZIP","*.7Z"};
		const char *lFilterDescription = "Archive files (*.zip, *.7z)";
		lTheOpenFileName = tinyfd_openFileDialog(("Select an archive file for Drive "+str+":").c_str(),"", sizeof(lFilterPatterns) / sizeof(lFilterPatterns[0]),lFilterPatterns,lFilterDescription,0);
		if (lTheOpenFileName) {
			fname = "\"" + GetNewStr(lTheOpenFileName) + "\"";
			paths.push_back(lTheOpenFileName);
		}
	} else {
		const char *lFilterPatterns[] = {"*.ima","*.img","*.vhd","*.fdi","*.hdi","*.nfd","*.nhd","*.d88","*.td0","*.hdm","*.xdf","*.iso","*.cue","*.bin","*.chd","*.mdf","*.mds","*.gog","*.ins","*.ccd","*.inst","*.IMA","*.IMG","*.VHD","*.FDI","*.HDI","*.NFD","*.NHD","*.D88","*.TD0","*.HDM","*.XDF","*.ISO","*.CUE","*.BIN","*.CHD","*.MDF","*.MDS","*.GOG","*.INS","*.CCD","*.INST"};
		const char *lFilterDescription = "Disk/CD image files";
		lTheOpenFileName = tinyfd_openFileDialog(((multiple?"Select image file(s) for Drive ":"Select an image file for Drive ")+str+":").c_str(),"", sizeof(lFilterPatterns) / sizeof(lFilterPatterns[0]),lFilterPatterns,lFilterDescription,multiple?1:0);
		if (lTheOpenFileName) {
			fname = "\"" + GetNewStr(lTheOpenFileName) + "\"";
			if (multiple) {
				const char *s = lTheOpenFileName;
				while (*s) {
					const char *b = s;
					while (*s && *s != '|') s++;
					if (b < s) paths.push_back(std::string(b,size_t(s-b)));
					if (*s == '|') s++;
				}
			}
			else {
				paths.push_back(lTheOpenFileName);
			}
		}
		if (multiple&&fname.size()) {
			files = std::regex_replace(fname, std::regex("\\|"), "\" \"");
		}
		while (multiple&&lTheOpenFileName&&systemmessagebox("Mount image files", MSG_Get("PROGRAM_MOUNT_MORE_IMAGES"),"yesno", "question", 1)) {
			lTheOpenFileName = tinyfd_openFileDialog(("Select image file(s) for Drive "+str+":").c_str(),"", sizeof(lFilterPatterns) / sizeof(lFilterPatterns[0]),lFilterPatterns,lFilterDescription,multiple?1:0);
			if (lTheOpenFileName) {
				fname = "\"" + GetNewStr(lTheOpenFileName) + "\"";
				files = files + " " + std::regex_replace(fname, std::regex("\\|"), "\" \"");
			}
		}
	}

	// FIXME: Ugh, it would be better to have an internal API for mounting ISO images and replacement.
	//        Running a command line to run IMGMOUNT is THE primary reason we cannot provide this menu
	//        command while running a guest OS, where it would be very useful!
	if (fname.size()||files.size()) {
		char type[15];
		if (!arc&&!files.size()) {
			char ext[5] = "";
			if (fname.size()>4)
				strcpy(ext, fname.substr(fname.size()-4).c_str());

			if(!strcasecmp(ext,".ima")) {
				strcpy(type,"-t floppy ");
			}
			else if((!strcasecmp(ext,".iso")) || (!strcasecmp(ext,".cue")) || (!strcasecmp(ext,".bin")) || (!strcasecmp(ext,".chd")) || (!strcasecmp(ext,".mdf")) || (!strcasecmp(ext,".mds")) || (!strcasecmp(ext,".gog")) || (!strcasecmp(ext,".ins")) || (!strcasecmp(ext, ".inst"))) {
				strcpy(type,"-t iso ");
			}
			else {
				strcpy(type,"");
			}
		} else {
			*type=0;
		}

		if (!arc) {
			bool cd = false;
			bool notcd = false;

			for (const auto &a : paths) {
				const char *c = a.c_str();
				const char *ext = strrchr(c,'.');/*FIXME: If no extension, this might interpret a path with a dot as a large extension*/
				bool is_cd = false;

				if (ext) {
					if (	!strcasecmp(ext,".iso") || !strcasecmp(ext,".cue") || !strcasecmp(ext,".bin") ||
							!strcasecmp(ext,".chd") || !strcasecmp(ext,".mdf") || !strcasecmp(ext,".mds") || !strcasecmp(ext,".gog") ||
							!strcasecmp(ext,".inst"))
						is_cd = true;
				}

				if (is_cd) cd = true;
				else notcd = true;
			}

			if (cd && !notcd) cdrom = true;
		}

		if (cdrom && !boot) {
			if (dos_kernel_disabled && !cdromreplace)
				return;

			if (drive >= 0)
				runImgmountISO(drive,paths,cdromreplace);
			else
				runImgmountISO(dev_spec,dev_spec_opts,paths,cdromreplace);
		}
		else {
			if (dos_kernel_disabled)
				return;
			if (drive < 0) /* this branch requires a drive letter */
				return;

			if (files.size()>CROSS_LEN*4) {
				systemmessagebox(MSG_Get("ERROR"),MSG_Get("PROGRAM_MOUNT_PATH_TOOLONG"),"ok","error", 1);
				return;
			}
			std::string mountstring = type;
			mountstring += drive;
			mountstring += ' ';
			mountstring += files.empty() ? fname : files;

			if(mountiro[drive - 'A'])
				mountstring += " -ro";

			if(cdromreplace)
				mountstring += " -replace";

			if(boot) {
				// Unmount existing image
				const std::string drive_num(1, drive - 'A' + '0');
				runImgmount((drive_num + " -u").c_str());

				// Mount by drive number
				mountstring[0] = drive - 'A' + '0';
				runImgmount(mountstring.c_str());

				std::string bootstr = "-Q ";
				bootstr += drive;
				bootstr += ':';
				runBoot(bootstr.c_str());

				std::string drive_warn = formatString(MSG_Get("PROGRAM_BOOT_FAILED"), (std::string(1, drive)).c_str());
				systemmessagebox(MSG_Get("ERROR"), drive_warn.c_str(), "ok", "error", 1);

				runImgmount((drive_num + " -u").c_str()); // unmount if boot failed
				return;
			}
			if(arc) {
				mountstring += " -q";
				runMount(mountstring.c_str());
			} else {
				qmount = true;
				runImgmount(mountstring.c_str());
				qmount = false;
			}
			chdir( Temp_CurrentDir );
			if (!Drives[drive - 'A']) {
				drive_warn= formatString(MSG_Get("PROGRAM_MOUNT_FAILED"), (std::string(1, drive)).c_str());
				systemmessagebox(MSG_Get("ERROR"),drive_warn.c_str(),"ok","error", 1);
				return;
			}
			else {
				if(!multiple && !lTheOpenFileName){
					chdir( Temp_CurrentDir );
					return;
				}
#if defined(MACOSX) || defined(LINUX)
				auto MSGX = MSG_GetUTF8;
#else
				auto MSGX = MSG_Get;
#endif
				std::string readonly = mountiro[drive - 'A'] ? "\n(" + std::string(MSGX("READONLY_MODE")) + ")" : "";
				std::string msg = MSGX("PROGRAM_MOUNT_IMAGE");
				std::string image, drive_warn;
				if(multiple){
					image = std::string(MSGX("DISK_IMAGE"));
					files.erase(std::remove(files.begin(), files.end(), '"'), files.end());
					drive_warn = formatString(msg.c_str(), image.c_str(), std::string(1, drive).c_str(),
							files.c_str(), readonly.c_str());
				}
				else if(lTheOpenFileName){
					image = arc ? std::string(MSGX("ARCHIVE")) : std::string(MSGX("DISK_IMAGE"));
					drive_warn = formatString(msg.c_str(), image.c_str(), std::string(1, drive).c_str(),
							GetNewStr(lTheOpenFileName).c_str(), readonly.c_str());
				}
				std::string title = MSGX("INFORMATION");
#if defined(MACOSX) || defined(LINUX)
				tinyfd_messageBox(title.c_str(), drive_warn.c_str(), "ok", "info", 1);
#else
				systemmessagebox(title.c_str(), drive_warn.c_str(), "ok", "info", 1);
#endif
			}
		}
	}
	chdir( Temp_CurrentDir );
#endif
}

void MenuBrowseFolder(char drive, std::string const& drive_type) {
	std::string str(1, drive);
	if (Drives[drive-'A']) {
		std::string drive_warn = formatString(MSG_Get("PROGRAM_ALREADY_MOUNTED"), str.c_str());
		systemmessagebox(MSG_Get("ERROR"),drive_warn.c_str(),"ok","error", 1);
		return;
	}
	if(control->SecureMode()) {
		systemmessagebox(MSG_Get("ERROR"),MSG_Get("PROGRAM_CONFIG_SECURE_DISALLOW"),"ok","error", 1);
		return;
	}
#if !defined(HX_DOS)
	std::string base = "DRIVE_TYPE_";
	std::string msg_key = base + std::string(drive_type);
	std::string title = formatString(MSG_Get("PROGRAM_MOUNT_SELECT_DRIVE"), str.c_str(),MSG_Get(msg_key.c_str()));
	if(drive_type=="CDROM")
		title += "\n" + std::string(MSG_Get("PROGRAM_MOUNT_CDROM_SUPPORT"));
#ifdef LINUX
	size_t aMessageLength = strlen(title.c_str());
	char *lMessage = (char *)malloc((aMessageLength * 2 + 1) * sizeof(char));
	CodePageGuestToHostUTF8(lMessage, title.c_str()) ;
	char const * lTheSelectFolderName = tinyfd_selectFolderDialog(lMessage, NULL);
	free(lMessage);
#else
	char const * lTheSelectFolderName = tinyfd_selectFolderDialog(title.c_str(), NULL);
#endif
	if (lTheSelectFolderName) {
		MountHelper(drive,GetNewStr(lTheSelectFolderName).c_str(),drive_type);
		std::string drive_warn = formatString(MSG_Get("PROGRAM_MOUNT_SUCCESS"), std::string(1, drive).c_str(), lTheSelectFolderName);
		if (Drives[drive-'A']) systemmessagebox(MSG_Get("INFORMATION"),drive_warn.c_str(), "ok", "info", 1);
	}
#endif
}

void MenuUnmountDrive(char drive) {
	if (!Drives[drive-'A']) {
		std::string drive_letter(1, drive);
		std::string drive_warn= formatString(MSG_Get("PROGRAM_MOUNT_NOT_MOUNTED"), drive_letter.c_str());
		systemmessagebox(MSG_Get("ERROR"),drive_warn.c_str(),"ok","error", 1);
		return;
	}

	/* 2026/05/14: When the guest OS is running, this command has a different meaning.
	 *             We cannot change drive letters or subunits after BOOTing, but this
	 *             command becomes a useful way for the user to say that they want to
	 *             change the CD-ROM image to "empty", meaning, an empty CD-ROM drive. */
	if (dos_kernel_disabled) {
		isoDrive *isodrv = dynamic_cast<isoDrive*>(Drives[drive-'A']);
		if (isodrv) {
			std::vector<std::string> paths;

			paths.push_back("empty");
			runImgmountISO(drive,paths,/*replace*/true);
		}
	}
	else {
		UnmountHelper(drive);
	}
}

void IDE_Eject_unmount(char drive) {
	if (Drives[drive-'A'] && dos_kernel_disabled) MenuUnmountDrive(drive);
}

void MenuBootDrive(char drive) {
	if(control->SecureMode()) {
		systemmessagebox(MSG_Get("ERROR"),MSG_Get("PROGRAM_CONFIG_SECURE_DISALLOW"),"ok","error", 1);
		return;
	}
	char str[] = "-Q A:";
	str[3]=drive;
	runBoot(str);
	std::string drive_letter(1, drive);
	std::string drive_warn= formatString(MSG_Get("PROGRAM_BOOT_FAILED"), drive_letter.c_str());
	systemmessagebox(MSG_Get("ERROR"),drive_warn.c_str(),"ok","error", 1);
}

void MenuBrowseProgramFile() {
	if(control->SecureMode()) {
		systemmessagebox(MSG_Get("ERROR"),MSG_Get("PROGRAM_CONFIG_SECURE_DISALLOW"),"ok","error", 1);
		return;
	}
	if (dos_kernel_disabled)
		return;
	std::string drive_warn;
	DOS_MCB mcb(dos.psp()-1);
	static std::string psp_name;
	psp_name = mcb.GetFileName();
	if(!psp_name.empty()&&psp_name!="COMMAND") {
		drive_warn=psp_name!="4DOS"? MSG_Get("PROGRAM_PROGRAM_ALREADY"): MSG_Get("PROGRAM_PROGRAM_ALREADY");
		systemmessagebox(MSG_Get("ERROR"),drive_warn.c_str(),"ok","error", 1);
		return;
	}

#if !defined(HX_DOS)
	char drv=' ';
	for (int i=2; i<DOS_DRIVES-1; i++) {
		if (!Drives[i]) {
			drv='A'+i;
			break;
		}
	}
	if (drv==' ') {
		for (int i=0; i<2; i++) {
			if (!Drives[i]) {
				drv='A'+i;
				break;
			}
		}
	}
	if (drv==' ') { // Fallback to C: if no free drive found
		if (!systemmessagebox(MSG_Get("WARNING"),MSG_Get("PROGRAM_WARN_QUICKLAUNCH"),"yesno", "question", 1)) {return;}
		drv='C';
	}
	mainMenu.get_item("mapper_quickrun").enable(false).refresh_item(mainMenu);

	char CurrentDir[512];
	char * Temp_CurrentDir = CurrentDir;
	getcwd(Temp_CurrentDir, 512);
	const char *lFilterPatterns[] = {"*.com","*.exe","*.bat","*.COM","*.EXE","*.BAT"};
	const char *lFilterDescription = "Executable files (*.com, *.exe, *.bat)";
	char const * lTheOpenFileName = tinyfd_openFileDialog("Select an executable file to launch","",6,lFilterPatterns,lFilterDescription,0);

	if (lTheOpenFileName) {
		const char *ext = strrchr(lTheOpenFileName,'.');
		struct stat st;
		std::string localname = lTheOpenFileName;
		std::string base = !FileDirExistCP(lTheOpenFileName) && FileDirExistUTF8(localname, lTheOpenFileName) ? localname : lTheOpenFileName;
		std::string full = base;
		if (stat(full.c_str(), &st) || !S_ISREG(st.st_mode)) {
			if(ext!=NULL) {
				systemmessagebox(MSG_Get("ERROR"),MSG_Get("PROGRAM_NO_EXECUTABLE"),"ok","error", 1);
				return;
			}
			full=base+".com";
			if (stat(full.c_str(), &st) || !S_ISREG(st.st_mode)) {
				full=base+".exe";
				if (stat(full.c_str(), &st) || !S_ISREG(st.st_mode)) {
					full=base+".bat";
					if (stat(full.c_str(), &st) || !S_ISREG(st.st_mode)) {
						systemmessagebox(MSG_Get("ERROR"), MSG_Get("PROGRAM_NO_EXECUTABLE"),"ok","error", 1);
						return;
					}
				}
			}
		}
		if(ext==NULL) {
			systemmessagebox(MSG_Get("ERROR"), MSG_Get("PROGRAM_NO_EXECUTABLE"),"ok","error", 1);
			return;
		}
		std::size_t found = full.find_last_of("/\\");
		std::string pathname = full.substr(0,found), filename = full.substr(found+1);
		clearline=true;
		bool exist=Drives[drv-'A'];
		char mountstring[DOS_PATHLENGTH+CROSS_LEN+20];
		char temp_str[3] = { 0,0,0 };
		temp_str[0]=drv;
		temp_str[1]=' ';
		strcpy(mountstring,temp_str);
		strcat(mountstring,"\"");
		strcat(mountstring,pathname.c_str());
#if defined(WIN32)
		if (pathname.size()==2&&pathname.back()==':') strcat(mountstring,"\\");
#endif
		strcat(mountstring," \"");
		strcat(mountstring," -Q -U");
		runMount(mountstring);
		if (!Drives[drv-'A']) {
			drive_warn = formatString(MSG_Get("PROGRAM_MOUNT_FAILED"), std::string(1, drv).c_str());
			systemmessagebox(MSG_Get("ERROR"),drive_warn.c_str(),"ok","error", 1);
			if (!dos_kernel_disabled) mainMenu.get_item("mapper_quickrun").enable(true).refresh_item(mainMenu);
			return;
		}
		uint8_t olddrv=DOS_GetDefaultDrive();
		DOS_SetDefaultDrive(drv-'A');

		char name1[DOS_PATHLENGTH+2], name2[DOS_PATHLENGTH+4], name3[DOS_PATHLENGTH+4];
		std::string msg="\r\nLaunching ";
		strcpy(name1,filename.c_str());
		msg+=std::string(name1)+"...\r\n";
		bool filename_not_8x3(const char *n);
		if (filename_not_8x3(name1)) {
			bool olduselfn=uselfn;
			uselfn=true;
			sprintf(name3,"\"%s\"",filename.c_str());
			if (DOS_GetSFNPath(name3,name2,false)) {
				char *p=strrchr_dbcs(name2, '\\');
				strcpy(name1,p==NULL?name2:p+1);
			}
			uselfn=olduselfn;
		}

		uint16_t n = (uint16_t)msg.size();
		DOS_WriteFile(STDERR,(uint8_t*)msg.c_str(),&n);

		chdir( Temp_CurrentDir );
		DOS_Shell shell;
		shell.Execute(name1," ");
		if (!strcasecmp(ext,".bat")) {
			bool echo=shell.echo;
			shell.echo=false;
			shell.RunInternal();
			shell.echo=echo;
		}
		if (!exist) {
			for (int i=0; i<1000; i++) CALLBACK_Idle();
			drive_warn= formatString(MSG_Get("PROGRAM_EXEC_FINISHED"),std::string(1, drv).c_str());
			if (systemmessagebox(MSG_Get("WARNING"),drive_warn.c_str(),"yesno", "question", 1)) {
				if (Drives[olddrv]) DOS_SetDefaultDrive(olddrv);
				char temp_str[3] = { 0,0,0 };
				temp_str[0]=drv;
				temp_str[1]=' ';
				strcpy(mountstring,temp_str);
				strcat(mountstring," -Q -U");
				runMount(mountstring);
			}
		}
		if (strcasecmp(ext,".bat")) {
			n=1;
			uint8_t c='\r';
			DOS_WriteFile(STDOUT,&c,&n);
			c='\n';
			DOS_WriteFile(STDOUT,&c,&n);
		}
		shell.ShowPrompt();
	}

	chdir( Temp_CurrentDir );
	if (!dos_kernel_disabled) mainMenu.get_item("mapper_quickrun").enable(true).refresh_item(mainMenu);
#endif
}

#if !defined(OSFREE)
class MOUNT : public Program {
public:
    std::vector<std::string> options;
    void Move_Z(char new_z) {
        char newz_drive = (char)toupper(new_z);
        int i_newz = (int)newz_drive - (int)'A';
        if (i_newz >= 0 && i_newz < DOS_DRIVES) {
            if(Drives[i_newz]) {
                WriteOut("Drive %c is already in use\n", new_z);
                return;
            }
            /* remap drives */
            Drives[i_newz] = Drives[ZDRIVE_NUM];
            Drives[ZDRIVE_NUM] = nullptr;
            DOS_EnableDriveMenu(i_newz + 'A');
            DOS_EnableDriveMenu(ZDRIVE_NUM + 'A');
            if (!first_shell) return; //Should not be possible
            /* Update environment */
            std::string line = "";
            char ppp[2] = { newz_drive,0 };
            std::string tempenv = ppp; tempenv += ":\\";
            std::string tempenvZ = std::string(1, 'A'+ZDRIVE_NUM); tempenvZ += ":\\";
            std::string tempenvz = std::string(1, 'a'+ZDRIVE_NUM); tempenvz += ":\\";
            if (first_shell->GetEnvStr("PATH", line)) {
                std::string::size_type idx = line.find('=');
                std::string value = line.substr(idx + 1, std::string::npos);
                while ((idx = value.find(tempenvZ)) != std::string::npos ||
                    (idx = value.find(tempenvz)) != std::string::npos)
                    value.replace(idx, 3, tempenv);
                line = value;
            }
            if (!line.size()) line = tempenv;
            first_shell->SetEnv("PATH", line.c_str());
            tempenv += "COMMAND.COM";
            first_shell->SetEnv("COMSPEC", tempenv.c_str());

            /* Update batch file if running from Z: (very likely: autoexec) */
            if (first_shell->bf) {
                std::string& name = first_shell->bf->filename;
                if (name.length() > 2 && name[0] == 'A'+ZDRIVE_NUM && name[1] == ':') name[0] = newz_drive;
            }
            /* Change the active drive */
            if (DOS_GetDefaultDrive() == ZDRIVE_NUM) DOS_SetDrive(i_newz);
            ZDRIVE_NUM = i_newz;
        }
        else
            WriteOut("Drive %c is not a valid drive\n", new_z);
    }
    void ListMounts(bool quiet, bool local) {
        char name[DOS_NAMELENGTH_ASCII],lname[LFN_NAMELENGTH+1];
        uint32_t size,hsize;uint16_t date;uint16_t time;uint8_t attr;
        /* Command uses dta so set it to our internal dta */
        RealPt save_dta = dos.dta();
        dos.dta(dos.tables.tempdta);
        DOS_DTA dta(dos.dta());

        if (!quiet) {
            WriteOut(MSG_Get("PROGRAM_MOUNT_STATUS_1"));
            WriteOut(MSG_Get("PROGRAM_MOUNT_STATUS_FORMAT"),MSG_Get("DRIVE"),MSG_Get("TYPE"),MSG_Get("LABEL"));
        }
        int cols=IS_PC98_ARCH?80:real_readw(BIOSMEM_SEG,BIOSMEM_NB_COLS);
        if (!cols) cols=80;
        if (!quiet) {
            for(int p = 1;p < cols;p++) WriteOut("-");
            WriteOut("\n");
        }
        bool none=true;
        for (int d = 0;d < DOS_DRIVES;d++) {
            if (!Drives[d]) continue;
            if (local && strncasecmp("local ", Drives[d]->GetInfo(), 6)) continue;
            if (quiet) {
                WriteOut(MSG_Get("PROGRAM_MOUNT_STATUS_2"), 'A'+d, Drives[d]->GetInfo()+(local && !strncasecmp("local ", Drives[d]->GetInfo(), 6)?16:0));
                continue;
            }
            char root[7] = {(char)('A'+d),':','\\','*','.','*',0};
            bool ret = DOS_FindFirst(root,DOS_ATTR_VOLUME);
            if (ret) {
                dta.GetResult(name,lname,size,hsize,date,time,attr);
                DOS_FindNext(); //Mark entry as invalid
            } else name[0] = 0;

            /* Change 8.3 to 11.0 */
            const char* dot = strchr(name, '.');
            if(dot && (dot - name == 8) ) {
                name[8] = name[9];name[9] = name[10];name[10] = name[11];name[11] = 0;
            }

            root[1] = 0; //This way, the format string can be reused.
            WriteOut(MSG_Get("PROGRAM_MOUNT_STATUS_FORMAT"),root, Drives[d]->GetInfo(),name);
            none=false;
        }
        if (none&&!quiet) WriteOut(MSG_Get("PROGRAM_IMGMOUNT_STATUS_NONE"));
        dos.dta(save_dta);
    }

    void Run(void) override {
        DOS_Drive *newdrive = NULL;
        std::string label;
        std::string umount;
        std::string newz;
        bool quiet=false;
        char drive;

        //Hack To allow long commandlines
        ChangeToLongCmd();
        /* Parse the command line */
        /* if the command line is empty show current mounts */
        if (!cmd->GetCount()) {
            ListMounts(false, false);
            return;
        }

        /* In secure mode don't allow people to change mount points.
         * Neither mount nor unmount */
        if(control->SecureMode()) {
            WriteOut(MSG_Get("PROGRAM_CONFIG_SECURE_DISALLOW"));
            return;
        }
		if (cmd->FindExist("/examples")||cmd->FindExist("-examples")) {
            resetcolor = true;
#if defined (WIN32) || defined(OS2)
            WriteOut(MSG_Get("PROGRAM_MOUNT_EXAMPLE"),"d:\\dosprogs","d:\\dosprogs","\"d:\\dos games\"","\"d:\\dos games\"","d:\\dosprogs","d:\\dosprogs","d:\\dosprogs","d:\\dosprogs","d:\\dosprogs","d:\\dosprogs","d:\\overlaydir");
#else
            WriteOut(MSG_Get("PROGRAM_MOUNT_EXAMPLE"),"~/dosprogs","~/dosprogs","\"~/dos games\"","\"~/dos games\"","~/dosprogs","~/dosprogs","~/dosprogs","~/dosprogs","~/dosprogs","~/dosprogs","~/overlaydir");
#endif
			return;
		}

        //look for -o options
        bool local = false;
        {
            std::string s;
            while (cmd->FindString("-o", s, true)) {
                if (!strcasecmp(s.c_str(), "local")) local = true;
                options.push_back(s);
            }
            if (local && !cmd->GetCount()) {
                ListMounts(false, true);
                return;
            }
        }

        if (cmd->FindExist("-q",true)) {
            quiet = true;
            if (!cmd->GetCount()) {
                ListMounts(true, local);
                return;
            }
        }

        bool path_relative_to_last_config = false;
        if (cmd->FindExist("-pr",true)) path_relative_to_last_config = true;

        /* Check for unmounting */
        if (cmd->FindString("-u",umount,false)) {
            const char *msg=UnmountHelper(umount[0]);
            if (!quiet) WriteOut(msg, toupper(umount[0]));
            return;
        }

        /* Check for moving Z: */
        /* Only allowing moving it once. It is merely a convenience added for the wine team */
        if (cmd->FindString("-z", newz,false)) {
            if (ZDRIVE_NUM != newz[0]-'A') Move_Z(newz[0]);
            return;
        }
        /* Show list of cdroms */
        if (cmd->FindExist("-cd",false)) {
            int num = SDL_CDNumDrives();
            if (!quiet) WriteOut(MSG_Get("PROGRAM_MOUNT_CDROMS_FOUND"),num);
            for (int i=0; i<num; i++) {
                if (!quiet) WriteOut("%2d. %s\n",i,SDL_CDName(i));
            }
            return;
        }

        bool nocachedir = false, nextdrive = false;

        if (force_nocachedir)
            nocachedir = true;

        if (cmd->FindExist("-nocachedir",true))
            nocachedir = true;

        if (cmd->FindExist("-nl",true))
            nextdrive = true;

        bool readonly = false;
        if (cmd->FindExist("-ro",true))
            readonly = true;
        if (cmd->FindExist("-rw",true))
            readonly = false;

        std::string type="dir";
        cmd->FindString("-t",type,true);
		std::transform(type.begin(), type.end(), type.begin(), ::tolower);
        bool iscdrom = (type =="cdrom"); //Used for mscdex bug cdrom label name emulation
        bool exist = false, removed = false;
        if (type=="floppy" || type=="dir" || type=="cdrom" || type =="overlay") {
            uint16_t sizes[4] = { 0 };
            uint8_t mediaid;
            std::string str_size = "";
            if (type=="floppy") {
                str_size="512,1,2880,2880";
                mediaid=0xF0;       /* Floppy 1.44 media */
            } else if (type=="dir" || type == "overlay") {
                // 512*32*32765==~500MB total size
                // 512*32*16000==~250MB total free size
                str_size="512,32,0,0";
                mediaid=0xF8;       /* Hard Disk */
            } else if (type=="cdrom") {
                str_size="2048,1,65535,0";
                mediaid=0xF8;       /* Hard Disk */
            } else {
                if (!quiet) WriteOut(MSG_Get("PROGAM_MOUNT_ILL_TYPE"),type.c_str());
                return;
            }
            /* Parse the free space in mb's (kb's for floppies) */
            std::string mb_size;
            if(cmd->FindString("-freesize",mb_size,true)) {
                char teststr[1024];
                uint16_t freesize = static_cast<uint16_t>(atoi(mb_size.c_str()));
                if (type=="floppy") {
                    // freesize in kb
                    sprintf(teststr,"512,1,2880,%d",freesize*1024/(512*1)>2880?2880:freesize*1024/(512*1));
                } else {
					//if (freesize>1919) freesize=1919;
					uint16_t numc=type=="cdrom"?1:32;
                    uint32_t total_size_cyl=32765;
					uint32_t tmp=(uint32_t)freesize*1024*1024/(type=="cdrom"?2048*1:512*32);
                    if(tmp > 65534) numc = type == "cdrom" ? (tmp + 65535) / 65536 : 64;
                    uint32_t free_size_cyl=(uint32_t)freesize*1024*1024/(numc*(type=="cdrom"?2048:512));
                    if (free_size_cyl>65534) free_size_cyl=65534;
                    if (total_size_cyl<free_size_cyl) total_size_cyl=free_size_cyl+10;
                    if (total_size_cyl>65534) total_size_cyl=65534;
                    sprintf(teststr,type=="cdrom"?"2048,%u,%u,%u":"512,%u,%u,%u",numc,total_size_cyl,free_size_cyl);
                }
                str_size=teststr;
            }

            cmd->FindString("-size",str_size,true);
            char number[21] = { 0 }; const char* scan = str_size.c_str();
            Bitu index = 0; Bitu count = 0;
            /* Parse the str_size string */
            while (*scan && index < 20 && count < 4) {
                if (*scan==',') {
                    number[index] = 0;
                    sizes[count++] = atoi(number);
                    index = 0;
                } else number[index++] = *scan;
                scan++;
            }
            if (count < 4) {
                number[index] = 0; //always goes correct as index is max 20 at this point.
                sizes[count] = atoi(number);
            }

            // get the drive letter
            cmd->FindCommand(1,temp_line);
            if ((temp_line.size() > 2) || ((temp_line.size()>1) && (temp_line[1]!=':'))) goto showusage;
            int i_drive = toupper(temp_line[0]);
            if (!isalpha(i_drive)) goto showusage;
            if ((i_drive - 'A') >= DOS_DRIVES || (i_drive - 'A') < 0) goto showusage;
            if (!cmd->FindCommand(2,temp_line)) {
                if (Drives[i_drive - 'A']) {
                    const char *info = Drives[i_drive - 'A']->GetInfo();
                    if (!quiet)
                        WriteOut(MSG_Get("PROGRAM_MOUNT_STATUS_2"), i_drive, info+(local&&!strncasecmp("local ", info, 6)?16:0));
                    else if (local&&!strncasecmp("local ", info, 6))
                        WriteOut("%s\n", info+16);
                    else if (!local)
                        WriteOut("%s\n", info);
                } else if (!quiet)
                    WriteOut(MSG_Get("PROGRAM_MOUNT_UMOUNT_NOT_MOUNTED"), i_drive);
                return;
            }
            if (!temp_line.size()) goto showusage;
			if (cmd->FindExist("-u",true)) {
                bool curdrv = toupper(i_drive)-'A' == DOS_GetDefaultDrive();
                const char *msg=UnmountHelper(i_drive);
                if(!quiet) WriteOut(msg, toupper(i_drive));
                if(!cmd->FindCommand(2, temp_line) || !temp_line.size()) return;
                if(curdrv && toupper(i_drive) - 'A' != DOS_GetDefaultDrive()) removed = true;
			}
            drive = static_cast<char>(i_drive);
            if (type == "overlay") {
                //Ensure that the base drive exists:
                if (!Drives[drive-'A']) {
                    if (!quiet) WriteOut(MSG_Get("PROGRAM_MOUNT_OVERLAY_NO_BASE"));
                    return;
                }
            } else if (Drives[drive-'A']) {
                bool found = false;
                if (!quiet) WriteOut(MSG_Get("PROGRAM_MOUNT_ALREADY_MOUNTED"),drive,Drives[drive-'A']->GetInfo());
                if (nextdrive)
                    for (int i=drive-'A'+1; i<DOS_DRIVES-1; i++) {
                        if (!Drives[i]) {
                            drive=i+'A';
                            found = true;
                            break;
                        }
                    }
                if (!found) return;
            }

            temp_line.erase(std::find_if(temp_line.rbegin(), temp_line.rend(), [](unsigned char ch) {return !
#if !(defined(_MSC_VER) && _MSC_VER < 1920)
            std::
#endif
			isspace(ch);}).base(), temp_line.end());
            if(path_relative_to_last_config && control->configfiles.size() && !Cross::IsPathAbsolute(temp_line)) {
		        std::string lastconfigdir(control->configfiles[control->configfiles.size()-1]);
                std::string::size_type pos = lastconfigdir.rfind(CROSS_FILESPLIT);
                if(pos == std::string::npos) pos = 0; //No directory then erase string
                lastconfigdir.erase(pos);
                if (lastconfigdir.length())	temp_line = lastconfigdir + CROSS_FILESPLIT + temp_line;
            }
#if !defined(OSFREE)
            bool is_physfs = temp_line.find(':',((temp_line[0]|0x20) >= 'a' && (temp_line[0]|0x20) <= 'z')?2:0) != std::string::npos;
#else
            bool is_physfs = false;
#endif
            struct stat test;
            //Win32 : strip tailing backslashes
            //os2: some special drive check
            //rest: substitute ~ for home
            bool failed = false;

            (void)failed;// MAY BE UNUSED

#if defined (RISCOS)
            // If the user provided a RISC OS style path, convert it to a Unix style path
            // TODO: Disable UnixLib's automatic path conversion and use RISC OS style paths internally?
            if (temp_line.find('$',0) != std::string::npos) {
                char fname[PATH_MAX];
                is_physfs = false;
                __unixify_std(temp_line.c_str(), fname, sizeof(fname), 0);
		temp_line = fname;
            }
#endif

#if defined (WIN32) || defined(OS2)
            // Windows: Workaround for LaunchBox
            if (is_physfs && temp_line.size()>4 && temp_line[0]=='\'' && toupper(temp_line[1])>='A' && toupper(temp_line[1])<='Z' && temp_line[2]==':' && (temp_line[3]=='/' || temp_line[3]=='\\') && temp_line.back()=='\'') {
                temp_line = temp_line.substr(1, temp_line.size()-2);
                is_physfs = temp_line.find(':',((temp_line[0]|0x20) >= 'a' && (temp_line[0]|0x20) <= 'z')?2:0) != std::string::npos;
            } else if (is_physfs && temp_line.size()>3 && temp_line[0]=='\'' && toupper(temp_line[1])>='A' && toupper(temp_line[1])<='Z' && temp_line[2]==':' && (temp_line[3]=='/' || temp_line[3]=='\\')) {
                std::string line=trim((char *)cmd->GetRawCmdline().c_str());
                std::size_t space=line.find(' ');
                if (space!=std::string::npos) {
                    line=trim((char *)line.substr(space).c_str());
                    std::size_t found=line.back()=='\''?line.find_last_of('\''):line.rfind("' ");
                    if (found!=std::string::npos&&found>2) {
                        temp_line=line.substr(1, found-1);
                        is_physfs = temp_line.find(':',((temp_line[0]|0x20) >= 'a' && (temp_line[0]|0x20) <= 'z')?2:0) != std::string::npos;
                    }
                }
            }
#else
            // Linux: Convert backslash to forward slash
            if (!is_physfs && temp_line.size() > 0) {
                for (size_t i=0;i < temp_line.size();i++) {
                    if (temp_line[i] == '\\')
                        temp_line[i] = '/';
                }
            }
#endif

            bool useh = false;
#if defined (WIN32)
            ht_stat_t htest;
#else
            struct stat htest;
#endif
#if defined (WIN32) || defined(OS2)
            /* Removing trailing backslash if not root dir so stat will succeed */
            if(temp_line.size() > 3 && temp_line[temp_line.size()-1]=='\\') temp_line.erase(temp_line.size()-1,1);
            if(temp_line.size() == 2 && toupper(temp_line[0])>='A' && toupper(temp_line[0])<='Z' && temp_line[1]==':') temp_line.append("\\");
            if(temp_line.size() > 4 && temp_line[0] == '\\' && temp_line[1] == '\\' && temp_line[2] != '\\' && std::count(temp_line.begin() + 3, temp_line.end(), '\\') == 1) temp_line.append("\\");
            notrycp = true;
            const host_cnv_char_t* host_name = CodePageGuestToHost(temp_line.c_str());
            notrycp = false;
            if (!is_physfs && stat(temp_line.c_str(),&test)) {
#endif
#if defined(WIN32)
                if (host_name == NULL || ht_stat(host_name, &htest)) failed = true;
                useh = true;
            } else if (!is_physfs && tryconvertcp && _waccess(host_name,0) && dos.loaded_codepage == 437) {
                uint16_t cp = GetACP(), cpbak = dos.loaded_codepage;
#if defined(USE_TTF)
                if ((ttf.inUse&&(cp<1250||cp>1259)&&cp!=437&&isSupportedCP(cp))||(!ttf.inUse&&(cp==932||cp==936||cp==949||cp==950||cp==951)))
#else
                if (cp==932||cp==936||cp==949||cp==950||cp==951)
#endif
                {
                    cpbak = dos.loaded_codepage;
                    dos.loaded_codepage = cp;
                    host_name = CodePageGuestToHost(temp_line.c_str());
                    std::string str = formatString(MSG_Get("PROGRAM_ASK_CHCP"), drive, cp, cp);
                    if (!host_name || ht_stat(host_name, &htest) || _waccess(host_name,0) || !systemmessagebox(MSG_Get("PROGRAM_CHANGING_CODEPAGE"),str.c_str(), "yesno", "question", 1))
                        dos.loaded_codepage = cpbak;
#if defined(USE_TTF)
                    else if (ttf.inUse) {
                        dos.loaded_codepage = cpbak;
                        toSetCodePage(NULL, cp, -1);
                    }
#endif
                    else {
                        MSG_Init();
                        DOSBox_SetSysMenu();
                        if (isDBCSCP()) {
                            ShutFontHandle();
                            InitFontHandle();
                            JFONT_Init();
                        }
                        SetupDBCSTable();
                        runRescan("-A -Q");
#if C_OPENGL && DOSBOXMENU_TYPE == DOSBOXMENU_SDLDRAW
                        if (OpenGL_using() && control->opt_lang.size() && lastcp && lastcp != dos.loaded_codepage)
                            UpdateSDLDrawTexture();
#endif
                    }
                    SwitchLanguage(cpbak, cp, false);
                }
            }
#elif defined (OS2)
                if (temp_line.size() <= 2) // Seems to be a drive.
                {
                    failed = true;
                    HFILE cdrom_fd = 0;
                    ULONG ulAction = 0;

                    APIRET rc = DosOpen((unsigned char*)temp_line.c_str(), &cdrom_fd, &ulAction, 0L, FILE_NORMAL, OPEN_ACTION_OPEN_IF_EXISTS,
                        OPEN_FLAGS_DASD | OPEN_SHARE_DENYNONE | OPEN_ACCESS_READONLY, 0L);
                    DosClose(cdrom_fd);
                    if (rc != NO_ERROR && rc != ERROR_NOT_READY)
                    {
                        failed = true;
                    } else {
                        failed = false;
                    }
                }
            }
#else
            if (!is_physfs && stat(temp_line.c_str(),&test)) {
                failed = true;
                Cross::ResolveHomedir(temp_line);
                //Try again after resolving ~
                if(!stat(temp_line.c_str(),&test)) failed = false;
            }
#endif
            if(failed) {
                if (!quiet) WriteOut(MSG_Get("PROGRAM_MOUNT_ERROR_1"),temp_line.c_str());
                return;
            }
            /* Not a switch so a normal directory/file */
            if (!is_physfs && !S_ISDIR(useh?htest.st_mode:test.st_mode)) {
#ifdef OS2
                HFILE cdrom_fd = 0;
                ULONG ulAction = 0;

                APIRET rc = DosOpen((unsigned char*)temp_line.c_str(), &cdrom_fd, &ulAction, 0L, FILE_NORMAL, OPEN_ACTION_OPEN_IF_EXISTS,
                    OPEN_FLAGS_DASD | OPEN_SHARE_DENYNONE | OPEN_ACCESS_READONLY, 0L);
                DosClose(cdrom_fd);
                if (rc != NO_ERROR && rc != ERROR_NOT_READY)
#endif
                {
                    is_physfs = true;
                    temp_line.insert(0, 1, ':');
                    /*if (!quiet) {
                        WriteOut(MSG_Get("PROGRAM_MOUNT_ERROR_2"),temp_line.c_str());
                        if (temp_line.length()>4) {
                            char ext[5];
                            strncpy(ext, temp_line.substr(temp_line.length()-4).c_str(), 4);
                            ext[4]=0;
                            if (!strcasecmp(ext, ".iso")||!strcasecmp(ext, ".cue")||!strcasecmp(ext, ".bin")||!strcasecmp(ext, ".chd")||!strcasecmp(ext, ".mdf")||!strcasecmp(ext, ".mds")||!strcasecmp(ext, ".ima")||!strcasecmp(ext, ".img")||!strcasecmp(ext, ".vhd")||!strcasecmp(ext, ".hdi"))
                                WriteOut(MSG_Get("PROGRAM_MOUNT_IMGMOUNT"),temp_line.c_str());
                        }
                    }
                    return;*/
                }
            }

            if (temp_line[temp_line.size()-1]!=CROSS_FILESPLIT) temp_line+=CROSS_FILESPLIT;
            if (temp_line.size()>DRIVE_INFO_PATH_MAX) { // a drive's info line, which a saved state keeps, holds the path whole
                if (!quiet) WriteOut(MSG_Get("PROGRAM_MOUNT_ERROR_TOO_LONG"),temp_line.c_str());
                return;
            }
            uint8_t bit8size=(uint8_t) sizes[1];
            exist = drive - 'A' < DOS_DRIVES && drive - 'A' >= 0 && Drives[drive - 'A'];
            if (type=="cdrom") {
                int num = -1;
                cmd->FindInt("-usecd",num,true);
                int error = 0;
                if (cmd->FindExist("-aspi",false)) {
                    MSCDEX_SetCDInterface(CDROM_USE_ASPI, num);
                } else if (cmd->FindExist("-ioctl_dio",false)) {
                    MSCDEX_SetCDInterface(CDROM_USE_IOCTL_DIO, num);
                } else if (cmd->FindExist("-ioctl_dx",false)) {
                    MSCDEX_SetCDInterface(CDROM_USE_IOCTL_DX, num);
#if defined (WIN32)
                } else if (cmd->FindExist("-ioctl_mci",false)) {
                    MSCDEX_SetCDInterface(CDROM_USE_IOCTL_MCI, num);
#endif
                } else if (cmd->FindExist("-noioctl",false)) {
                    MSCDEX_SetCDInterface(CDROM_USE_SDL, num);
                } else {
#if defined (WIN32)
                    int id, major, minor;
                    DOSBox_CheckOS(id, major, minor);
                    if ((id==VER_PLATFORM_WIN32_NT) && (major>5)) {
                        // Vista/above
                        MSCDEX_SetCDInterface(CDROM_USE_IOCTL_DX, num);
                    } else {
                        MSCDEX_SetCDInterface(CDROM_USE_IOCTL_DIO, num);
                    }
#else
                    MSCDEX_SetCDInterface(CDROM_USE_IOCTL_DIO, num);
#endif
                }
                if (is_physfs) {
#if !defined(OSFREE)
                    newdrive  = new physfscdromDrive(drive,temp_line.c_str(),sizes[0],bit8size,sizes[2],0,mediaid,error,options);
#else
                    WriteOut("Physfs cdromdrive not supported\n");
                    return;
#endif
                }
                else {
                    newdrive  = new cdromDrive(drive,temp_line.c_str(),sizes[0],bit8size,sizes[2],sizes[3],mediaid,error,options);
                }
                // Check Mscdex, if it worked out...
                if(!quiet)
                    switch(error) {
                    case 0:   WriteOut(MSG_Get("MSCDEX_SUCCESS"));                break;
                    case 1:   WriteOut(MSG_Get("MSCDEX_ERROR_MULTIPLE_CDROMS"));  break;
                    case 2:   WriteOut(MSG_Get("MSCDEX_ERROR_NOT_SUPPORTED"));    break;
                    case 3:   WriteOut(MSG_Get("MSCDEX_ERROR_PATH"));             break;
                    case 4:   WriteOut(MSG_Get("MSCDEX_TOO_MANY_DRIVES"));        break;
                    case 5:   WriteOut(MSG_Get("MSCDEX_LIMITED_SUPPORT"));        break;
                    case 10:   WriteOut(MSG_Get("PROGRAM_MOUNT_PHYSFS_ERROR")); WriteOut(MSG_Get("PROGRAM_MOUNT_IMGMOUNT")); break;
                    default:   WriteOut(MSG_Get("MSCDEX_UNKNOWN_ERROR"));          break;
                    }
                if (error && error!=5) {
                    delete newdrive;
                    return;
                }
            } else {
                /* Give a warning when mount c:\ or the / */
                if (mountwarning && !quiet && !nowarn) {
#if defined (WIN32) || defined(OS2)
                    if( (temp_line == "c:\\") || (temp_line == "C:\\") ||
                        (temp_line == "c:/") || (temp_line == "C:/")    )
                        WriteOut(MSG_Get("PROGRAM_MOUNT_WARNING_WIN"));
#else
                    if(temp_line == "/") WriteOut(MSG_Get("PROGRAM_MOUNT_WARNING_OTHER"));
#endif
                }
                if (is_physfs) {
#if !defined(OSFREE)
                    int error = 0;
                    newdrive=new physfsDrive(drive,temp_line.c_str(),sizes[0],bit8size,sizes[2],sizes[3],mediaid,error,options);
                    if (error) {
                        if (!quiet) {WriteOut(MSG_Get("PROGRAM_MOUNT_PHYSFS_ERROR"));WriteOut(MSG_Get("PROGRAM_MOUNT_IMGMOUNT"));}
                        delete newdrive;
                        return;
                    }
#else
                    WriteOut("Physfs not supported\n");
                    return;
#endif
                } else if(type == "overlay") {
#if !defined(OSFREE)
                  physfsDrive* pdp = dynamic_cast<physfsDrive*>(Drives[drive-'A']);
                  physfscdromDrive* pcdp = dynamic_cast<physfscdromDrive*>(Drives[drive-'A']);
                  if (pdp && !pcdp) {
                      if (pdp->setOverlaydir(temp_line.c_str()))
                          WriteOut(MSG_Get("PROGRAM_MOUNT_OVERLAY_STATUS"),(temp_line+(temp_line.size()&&temp_line.back()!=CROSS_FILESPLIT?std::string(1, CROSS_FILESPLIT):"")+std::string(1, drive)+"_DRIVE").c_str(),drive);
                      else
                          WriteOut(MSG_Get("PROGRAM_MOUNT_OVERLAY_ERROR"));
                      return;
                  }
                  localDrive* ldp = dynamic_cast<localDrive*>(Drives[drive-'A']);
                  cdromDrive* cdp = dynamic_cast<cdromDrive*>(Drives[drive-'A']);
                  if(!ldp || cdp || pcdp) {
                      if(!quiet) WriteOut(MSG_Get("PROGRAM_MOUNT_OVERLAY_INCOMPAT_BASE"));
                      return;
                  }
                  std::string base = ldp->getBasedir();
                  uint8_t o_error = 0;
                  newdrive = new Overlay_Drive(base.c_str(),temp_line.c_str(),sizes[0],bit8size,sizes[2],sizes[3],mediaid,o_error,options);
                  //Erase old drive on success
                  if (newdrive) {
                      if (o_error) {
                          if (quiet) {delete newdrive;return;}
                          if (o_error == 1) WriteOut(MSG_Get("PROGRAM_MOUNT_OVERLAY_MIXED_BASE"));
                          else if (o_error == 2) WriteOut(MSG_Get("PROGRAM_MOUNT_OVERLAY_SAME_AS_BASE"));
                          else WriteOut(MSG_Get("PROGRAM_MOUNT_OVERLAY_ERROR"));
                          delete newdrive;
                          return;
                      } else {
                          Overlay_Drive* odrive=dynamic_cast<Overlay_Drive*>(newdrive);
                          if (odrive!=NULL) {
                              odrive->ovlnocachedir = nocachedir;
                              odrive->ovlreadonly = readonly;
                          }
                      }

                      //Copy current directory if not marked as deleted.
                      if (newdrive->TestDir(ldp->curdir)) {
                          strcpy(newdrive->curdir,ldp->curdir);
                      }

                      if (Drives[drive-'A'] != NULL) {
                          if (dynamic_cast<Overlay_Drive*>(Drives[drive-'A']) != NULL) { /* Yeah, this relies on RTTI but it's probably worth it */
                              /* Let the user know in case experience with other OSes or emulators leads them to think
                               * that they can "stack" overlays by mounting multiple times. */
                              WriteOut(MSG_Get("PROGRAM_MOUNT_OVERLAY_REPLACE"));
                          }
                          delete Drives[drive-'A'];
                          Drives[drive-'A'] = nullptr;
                      }
                  } else {
                      if (!quiet) WriteOut(MSG_Get("PROGRAM_MOUNT_OVERLAY_ERROR"));
                      return;
                  }
#else
                  WriteOut("overlay fs not supported\n");
                  return;
#endif
              } else {
                    newdrive=new localDrive(temp_line.c_str(),sizes[0],bit8size,sizes[2],sizes[3],mediaid,options);
                    newdrive->nocachedir = nocachedir;
                    newdrive->readonly = readonly;
                }
            }
        } else {
            if (!quiet) WriteOut(MSG_Get("PROGRAM_MOUNT_ILL_TYPE"),type.c_str());
            return;
        }
        if (!newdrive) E_Exit("DOS:Can't create drive");
        Drives[drive-'A']=newdrive;
        if (removed && !exist) DOS_SetDefaultDrive(drive-'A');
        DOS_EnableDriveMenu(drive);
        /* Set the correct media byte in the table */
        mem_writeb(Real2Phys(dos.tables.mediaid)+((unsigned int)drive-'A')*dos.tables.dpb_size,newdrive->GetMediaByte());
        lastmount = drive;
        if (!quiet) {
			if (type != "overlay") WriteOut(MSG_Get("PROGRAM_MOUNT_STATUS_2"),drive,newdrive->GetInfo());
			else WriteOut(MSG_Get("PROGRAM_MOUNT_OVERLAY_STATUS"),temp_line.c_str(),drive);
		}
        /* check if volume label is given and don't allow it to updated in the future */
        if (cmd->FindString("-label",label,true)) newdrive->SetLabel(label.c_str(),iscdrom,false);
        /* For hard drives set the label to DRIVELETTER_Drive.
         * For floppy drives set the label to DRIVELETTER_Floppy.
         * This way every drive except cdroms should get a label.*/
        else if(type == "dir" || type == "overlay") {
#if defined (WIN32) || defined(OS2)
            if(temp_line.size()==3 && toupper(drive) == toupper(temp_line[0]))  {
                // automatic mount
            } else {
                label = drive; label += "_DRIVE";
                newdrive->SetLabel(label.c_str(),iscdrom,false);
            }
#endif
        } else if(type == "floppy") {
#if defined (WIN32) || defined(OS2)
            if(temp_line.size()==3 && toupper(drive) == toupper(temp_line[0]))  {
                // automatic mount
            } else {
                label = drive; label += "_FLOPPY";
                newdrive->SetLabel(label.c_str(),iscdrom,true);
            }
#endif
        }
        if(type == "floppy") {
            incrementFDD();
            updateFloppyDPT();
	}
        return;
showusage:
        resetcolor = true;
        WriteOut(MSG_Get("PROGRAM_MOUNT_USAGE"));
        return;
    }
};

static void MOUNT_ProgramStart(Program * * make) {
    *make=new MOUNT;
}
#endif

void runMount(const char *str) {
#if !defined(OSFREE)
	MOUNT mount;
	mount.cmd=new CommandLine("MOUNT", str);
	mount.Run();
#endif
}

void GUI_Run(bool pressed);

#if !defined(OSFREE)
class CFGTOOL : public Program {
public:
    void Run(void) override {
        if (cmd->FindExist("-?", false) || cmd->FindExist("/?", false)) {
			WriteOut(MSG_Get("PROGRAM_CFGTOOL_HELP"));
            return;
		}
        GUI_Run(false); /* So that I don't have to run the keymapper on every setup of mine just to get the GUI --J.C */
    }
};

static void CFGTOOL_ProgramStart(Program * * make) {
    *make=new CFGTOOL;
}
#endif

extern bool custom_bios;
extern size_t custom_bios_image_size;
extern Bitu custom_bios_image_offset;
extern unsigned char *custom_bios_image;
extern uint32_t floppytype;
extern bool boot_debug_break;
extern Bitu BIOS_bootfail_code_offset;

void DisableINT33();
void EMS_DoShutDown();
void XMS_DoShutDown();
void DOS_DoShutDown();
void GUS_DOS_Shutdown();
void SBLASTER_DOS_Shutdown();

unsigned char PC98_ITF_ROM[0x8000];
bool PC98_ITF_ROM_init = false;
unsigned char PC98_BANK_Select = 0x12;

class PC98ITFPageHandler : public PageHandler {
public:
    PC98ITFPageHandler() : PageHandler(PFLAG_READABLE|PFLAG_HASROM) {}
    PC98ITFPageHandler(Bitu flags) : PageHandler(flags) {}
    HostPt GetHostReadPt(PageNum phys_page) override {
        return PC98_ITF_ROM+(phys_page&0x7)*MEM_PAGESIZE;
    }
    HostPt GetHostWritePt(PageNum phys_page) override {
        return PC98_ITF_ROM+(phys_page&0x7)*MEM_PAGESIZE;
    }
    void writeb(PhysPt addr,uint8_t val) override {
        LOG(LOG_CPU,LOG_ERROR)("Write %x to rom at %x",(int)val,(int)addr);
    }
    void writew(PhysPt addr,uint16_t val) override {
        LOG(LOG_CPU,LOG_ERROR)("Write %x to rom at %x",(int)val,(int)addr);
    }
    void writed(PhysPt addr,uint32_t val) override {
        LOG(LOG_CPU,LOG_ERROR)("Write %x to rom at %x",(int)val,(int)addr);
    }
};

PC98ITFPageHandler          mem_itf_rom;

bool FDC_AssignINT13Disk(unsigned char drv);
void MEM_RegisterHandler(Bitu phys_page,PageHandler * handler,Bitu page_range);
void MEM_ResetPageHandler_Unmapped(Bitu phys_page, Bitu pages);
bool MEM_map_ROM_physmem(Bitu start,Bitu end);
PageHandler &Get_ROM_page_handler(void);

// Normal BIOS is in the BIOS memory area
// ITF is in its own buffer, served by mem_itf_rom
void PC98_BIOS_Bank_Switch(void) {
    if (PC98_BANK_Select == 0x00) {
        MEM_RegisterHandler(0xF8,&mem_itf_rom,0x8);
    }
    else {
        MEM_RegisterHandler(0xF8,&Get_ROM_page_handler(),0x8);
    }

    PAGING_ClearTLB();
}

// BIOS behavior suggests a reset signal puts the BIOS back
void PC98_BIOS_Bank_Switch_Reset(void) {
    LOG_MSG("PC-98 43Dh mapping BIOS back into top of RAM");
    PC98_BANK_Select = 0x12;
    PC98_BIOS_Bank_Switch();
#if 0
    Bitu DEBUG_EnableDebugger(void);
    DEBUG_EnableDebugger();
#endif
}

void pc98_43d_write(Bitu port,Bitu val,Bitu iolen) {
    (void)port;
    (void)iolen;

    LOG_MSG("PC-98 43Dh BIOS bank switching write: 0x%02x",(unsigned int)val);

    switch (val) {
        case 0x00: // ITF
        case 0x10:
        case 0x18:
            PC98_BANK_Select = 0x00;
            PC98_BIOS_Bank_Switch();
            break;
        case 0x12: // BIOS
            PC98_BANK_Select = 0x12;
            PC98_BIOS_Bank_Switch();
            break;
        default:
            LOG_MSG("PC-98 43Dh BIOS bank switching write: 0x%02x unknown value",(unsigned int)val);
            break;
    }
}

int IDE_MatchCDROMDrive(char drv);

#if defined(WIN32)
#include <fcntl.h>
#else
#if defined(MACOSX)
#define _DARWIN_C_SOURCE
#endif
#include <sys/file.h>
#if defined(__linux__) && !defined(__GLIBC__)
// musl libc does not need 64 suffix to work with files > 2 GiB
#define fopen64 fopen
#define fseeko64 fseeko
#define ftello64 ftello
#endif
#endif
FILE *retfile = NULL;
FILE * fopen_lock(const char * fname, const char * mode, bool &readonly) {
    std::string fmode = mode;
    if (lockmount && fmode.size()>1 && fmode.back()=='+') {
#if defined(WIN32)
        HANDLE hFile = CreateFile(fname, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if (hFile == INVALID_HANDLE_VALUE) {
            const host_cnv_char_t* host_name = CodePageGuestToHost(fname);
            if (host_name != NULL) hFile = CreateFileW(host_name, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        }
        if (hFile == INVALID_HANDLE_VALUE) {fmode.pop_back();readonly=true;goto next;}
        int nHandle = _open_osfhandle((intptr_t)hFile, _O_RDONLY);
        if (nHandle == -1) {CloseHandle(hFile);return NULL;}
        retfile = _fdopen(nHandle, fmode.c_str());
        if(!retfile) {CloseHandle(hFile);return NULL;}
        LockFile(hFile, 0, 0, 0xFFFFFFFF, 0xFFFFFFFF);
#else
        retfile = fopen64(fname, fmode.c_str());
        if (retfile == NULL) {fmode.pop_back();readonly=true;goto next;} /* did you know fopen returns NULL if it cannot open the file? */

        int fd = fileno(retfile);
        int fdflags = fcntl(fd, F_GETFD);
        if (fdflags >= 0)
            fcntl(fd, F_SETFD, fdflags | FD_CLOEXEC); /* Prevent the file lock from being retained by child processes across exec(). */
        
        int lock = flock(fileno(retfile), LOCK_EX | LOCK_NB); /* did you know fileno() assumes retfile != NULL and you will segfault if that is wrong? */
        if (lock < 0) {
            fclose(retfile); /* don't leak file handles on failure to flock() */
            return NULL;
        }
#endif
    } else {
next:
        retfile = fopen64(fname, fmode.c_str());
#if defined(WIN32)
        if (retfile == NULL) {
            const host_cnv_char_t* host_name = CodePageGuestToHost(fname);
            if (host_name != NULL) {
                const size_t size = fmode.size()+1;
                wchar_t* wmode = new wchar_t[size];
                mbstowcs (wmode, fmode.c_str(), size);
                retfile = _wfopen(host_name, wmode);
                delete[] wmode;
            }
        }
#endif
    }
    return retfile;
}

/* SDL main now allows storing the bootcode to load into memory AFTER DOS kernel shutdown */
extern std::vector<uint8_t> boot_code_image;
extern PhysPt boot_code_image_load_to;
extern uint16_t boot_code_image_stack_ss;
extern uint16_t boot_code_image_stack_sp;

/*! \brief          BOOT.COM utility to boot a floppy or hard disk device.
 *
 *  \description    Users will use this command to boot a guest operating system from
 *                  a disk image. Options are provided to specify the device to boot
 *                  from (if the image is already assigned) or a floppy disk image
 *                  specified on the command line.
 */
class BOOT : public Program {
public:
    BOOT(const unsigned int fl=0) : Program(fl) {
        for (size_t i=0;i < MAX_SWAPPABLE_DISKS;i++) newDiskSwap[i] = NULL;
    }
    virtual ~BOOT() {
        for (size_t i=0;i < MAX_SWAPPABLE_DISKS;i++) {
            if (newDiskSwap[i] != NULL) {
                newDiskSwap[i]->Release();
                newDiskSwap[i] = NULL;
            }
        }
    }
    /*! \brief      Array of disk images to add to floppy swaplist
     */
    imageDisk* newDiskSwap[MAX_SWAPPABLE_DISKS] = {};

private:

    /*! \brief      Open a file as a disk image and return FILE* handle and size
     */
    FILE *getFSFile_mounted(char const* filename, uint32_t *ksize, uint32_t *bsize, uint8_t *error) {
        //if return NULL then put in error the errormessage code if an error was requested
        bool tryload = (*error)?true:false;
        *error = 0;
        uint8_t drive;
        char fullname[DOS_PATHLENGTH];

        localDrive* ldp=nullptr;
		bool readonly=wpcolon&&strlen(filename)>1&&filename[0]==':';
        if (!DOS_MakeName(DOS_QuotedWord(readonly?filename+1:filename).c_str(),fullname,&drive)) return NULL;

        try {
            ldp=dynamic_cast<localDrive*>(Drives[drive]);
            if(!ldp) return NULL;

            FILE *tmpfile = ldp->GetSystemFilePtr(fullname, "rb");
            if(tmpfile == NULL) {
                if (!tryload) *error=1;
                return NULL;
            }

            // get file size
            fseek(tmpfile,0L, SEEK_END);
            *ksize = uint32_t(ftell(tmpfile) / 1024);
            *bsize = uint32_t(ftell(tmpfile));
            fclose(tmpfile);

			if (!readonly)
				tmpfile = ldp->GetSystemFilePtr(fullname, "rb+");
            if(readonly || tmpfile == NULL) {
//              if (!tryload) *error=2;
//              return NULL;
                WriteOut(MSG_Get("PROGRAM_BOOT_WRITE_PROTECTED"));
                tmpfile = ldp->GetSystemFilePtr(fullname, "rb");
                if(tmpfile == NULL) {
                    if (!tryload) *error=1;
                    return NULL;
                }
            }

            return tmpfile;
        }
        catch(...) {
            return NULL;
        }
    }

    /*! \brief      Open a file as a disk image and return FILE* handle and size
     */
    FILE *getFSFile(char const * filename, uint32_t *ksize, uint32_t *bsize,bool tryload=false) {
        uint8_t error = tryload?1:0;
        FILE* tmpfile = getFSFile_mounted(filename,ksize,bsize,&error);
        if(tmpfile) return tmpfile;
        //File not found on mounted filesystem. Try regular filesystem
        std::string filename_s(filename);
        Cross::ResolveHomedir(filename_s);
		bool readonly=wpcolon&&filename_s.length()>1&&filename_s[0]==':';
		if (!readonly)
			tmpfile = fopen_lock(filename_s.c_str(),"rb+",readonly);
        if(readonly || !tmpfile) {
            if( (tmpfile = fopen(readonly?filename_s.c_str()+1:filename_s.c_str(),"rb")) ) {
                //File exists; So can't be opened in correct mode => error 2
//              fclose(tmpfile);
//              if(tryload) error = 2;
                WriteOut(MSG_Get("PROGRAM_BOOT_WRITE_PROTECTED"));
                fseek(tmpfile,0L, SEEK_END);
                *ksize = uint32_t(ftell(tmpfile) / 1024);
                *bsize = uint32_t(ftell(tmpfile));
                return tmpfile;
            }
            // Give the delayed errormessages from the mounted variant (or from above)
            if(error == 1) WriteOut(MSG_Get("PROGRAM_BOOT_NOT_EXIST"));
            if(error == 2) WriteOut(MSG_Get("PROGRAM_BOOT_NOT_OPEN"));
            return NULL;
        }
        fseek(tmpfile,0L, SEEK_END);
        *ksize = uint32_t(ftell(tmpfile) / 1024);
        *bsize = uint32_t(ftell(tmpfile));
        return tmpfile;
    }

    /*! \brief      Utility function to print generic boot error
     */
    void printError(void) {
        resetcolor = true;
        WriteOut(MSG_Get("PROGRAM_BOOT_PRINT_ERROR"));
    }

public:

    /*! \brief      Program entry point, when the command is run
     */
    void Run(void) override {
        std::string tmp;
        std::string bios;
        std::string boothax_str;
        std::string el_torito_mode="noemu";
        std::string el_torito;
        bool pc98_640x200 = true;
        bool pc98_show_graphics = false;
        bool bios_boot = false;
        bool convertro = false;
        bool zeromem = false;
        bool force = false;
        bool auto_floppy = false;
        bool auto_cdrom = false;
        int loadseg_user = -1;
        int convimg = -1;
        int quiet = 0;

        //Hack To allow long commandlines
        ChangeToLongCmd();

        boot_debug_break = false;
        if (cmd->FindExist("-debug",true))
            boot_debug_break = true;

        if (cmd->FindExist("-zeromem",true))
            zeromem = true;

        //look for -el-torito parameter and remove it from the command line.
        //This is copy-pasta to be consistent with the IMGMOUNT command which accepts this as either -el-torito or -bootcd.
        //But with one important difference: Unlike IMGMOUNT which only supports bootable floppy emulation, this version lets
        //you specify any other mode, though at this time, only "no emulation" mode is supported. You specify it as a =suffix
        //i.e. -el-torito d:=noemu. No emulation mode is default, the IMGMOUNT --el-torito is still recommended for booting
        //floppy emulation at this time.
        cmd->FindString("-el-torito",el_torito,true);
        if(el_torito == "") cmd->FindString("-bootcd", el_torito, true);

        if (!el_torito.empty()) {
            size_t o = el_torito.find_last_of('=');
            if (o != std::string::npos && (o+1) < el_torito.length()) {
                el_torito_mode = el_torito.substr(o+1);
                el_torito = el_torito.substr(0,o);
            }
        }

        // debugging options
        if (cmd->FindExist("-pc98-640x200",true))
            pc98_640x200 = true;
        if (cmd->FindExist("-pc98-640x400",true))
            pc98_640x200 = false;
        if (cmd->FindExist("-pc98-graphics",true))
            pc98_show_graphics = true;

        if (cmd->FindExist("-q",true))
            quiet = 1;
        if (cmd->FindExist("-qq",true))
            quiet = 2;

        if (cmd->FindExist("-force",true))
            force = true;

        if (cmd->FindExist("-convertfatro",true)) {
            convimg = 1;
            convertro = true;
        }

        if (cmd->FindExist("-convertfat",true))
            convimg = 1;

        if (cmd->FindExist("-noconvertfat",true))
            convimg = 0;

        if (cmd->FindString("-bios",bios,true))
            bios_boot = true;

        cmd->FindString("-load-seg",tmp,true);
        if (!tmp.empty())
            loadseg_user = strtoul(tmp.c_str(),NULL,0);

        if(cmd->FindExist("-auto-floppy", true))
            // Mount an empty floppy image if no floppy is mounted to enable mounting
            // floppy images after booting a guest OS.
            auto_floppy = true; 

        if(cmd->FindExist("-auto-cdrom", true))
            // Mount an empty CD-ROM image if no CD-ROM is mounted to enable mounting
            // CD-ROM images after booting a guest OS.
            auto_cdrom = true;

        cmd->FindString("-boothax",boothax_str,true);

        if (boothax_str == "msdos") // WARNING: For MS-DOS only, including MS-DOS 7/8 included in Windows 95/98/ME.
            boothax = BOOTHAX_MSDOS; // do NOT use while in the graphical interface of Windows 95/98/ME especially a DOS VM.
        else if (boothax_str == "")
            boothax = BOOTHAX_NONE;
        else {
            if (!quiet) WriteOut(MSG_Get("PROGRAM_BOOT_UNKNOWN_BOOTHAX"));
            return;
        }

        /* In secure mode don't allow people to boot stuff.
         * They might try to corrupt the data on it */
        if(control->SecureMode()) {
            if (!quiet) WriteOut(MSG_Get("PROGRAM_CONFIG_SECURE_DISALLOW"));
            return;
        }

        if (bios_boot) {
            uint32_t isz1,isz2;

            if (bios.empty()) {
                if (!quiet) WriteOut(MSG_Get("PROGRAM_BOOT_SPECIFY_FILE"));
                return;
            }

            // NOTES:
            //
            // Regarding PC-98 mode, you should use an older BIOS image.
            // The PC-9821 ROM image(s) I have appear to rely on bank
            // switching parts of itself to boot up and operate.
            //
            // Update: I found some PC-9801 ROM BIOS images online, which
            //         ALSO seem to have a BIOS.ROM, ITF.ROM, etc...
            //
            //         So, this command will not be able to run those
            //         images until port 43Dh (the I/O port used for
            //         bank switching) is implemented in DOSBox-X.
            //
            // In IBM PC/AT mode, this should hopefully allow using old
            // 386/486 BIOSes in DOSBox-X.

            /* load it */
            FILE *romfp = getFSFile(bios.c_str(), &isz1, &isz2);
            if (romfp == NULL) {
                if (!quiet) WriteOut(MSG_Get("PROGRAM_BOOT_BIOS_OPEN_ERROR"));
                return;
            }
            Bitu loadsz = (isz2 + 0xFU) & (~0xFU);
            if (loadsz == 0) loadsz = 0x10;
            if (loadsz > (IS_PC98_ARCH ? 0x18000u : 0x20000u)) loadsz = (IS_PC98_ARCH ? 0x18000u : 0x20000u);
            Bitu segbase = 0x100000 - loadsz;
            LOG_MSG("Loading BIOS image %s to 0x%lx, 0x%lx bytes",bios.c_str(),(unsigned long)segbase,(unsigned long)loadsz);
            fseek(romfp, 0, SEEK_SET);

            // To avoid crashes should any interrupt be called on the way to running the BIOS,
            // don't actually map it in until it's good and ready to go.
            if (custom_bios_image != NULL) delete[] custom_bios_image;
            custom_bios_image_size = loadsz;
            custom_bios_image_offset = segbase;
            custom_bios_image = new unsigned char[custom_bios_image_size];

            size_t readResult = fread(custom_bios_image,loadsz,1,romfp);
            fclose(romfp);
            if (readResult != 1) {
                LOG(LOG_IO, LOG_ERROR) ("Reading error in Run\n");
                return;
            }

            if (IS_PC98_ARCH) {
                // The PC-98 BIOS has a bank switching system where at least the last 32KB
                // can be switched to an Initial Firmware Test BIOS, which initializes the
                // system then switches back to the full 96KB visible during runtime.
                //
                // We can emulate the same if a file named ITF.ROM exists in the same directory
                // as the BIOS image we were given.
                //
                // To enable multiple ITFs per ROM image, we first try <bios filename>.itf.rom
                // before trying itf.rom, for the user's convenience.
                FILE *itffp;

                                   itffp = getFSFile((bios + ".itf.rom").c_str(), &isz1, &isz2);
                if (itffp == NULL) itffp = getFSFile((bios + ".ITF.ROM").c_str(), &isz1, &isz2);
                if (itffp == NULL) itffp = getFSFile("itf.rom", &isz1, &isz2);
                if (itffp == NULL) itffp = getFSFile("ITF.ROM", &isz1, &isz2);

                if (itffp != NULL && isz2 <= 0x8000ul) {
                    LOG_MSG("Found ITF (initial firmware test) BIOS image (0x%lx bytes)",(unsigned long)isz2);

                    memset(PC98_ITF_ROM,0xFF,sizeof(PC98_ITF_ROM));
                    readResult = fread(PC98_ITF_ROM,isz2,1,itffp);
                    fclose(itffp);
                    if (readResult != 1) {
                        LOG(LOG_IO, LOG_ERROR) ("Reading error in Run\n");
                        return;
                    }
                    PC98_ITF_ROM_init = true;
                }

                IO_RegisterWriteHandler(0x43D,pc98_43d_write,IO_MB);
            }

            custom_bios = true;

            /* boot it */
            throw int(8);
        }

        FILE *usefile_1=NULL;
        FILE *usefile_2=NULL;
        Bitu i=0;
        uint32_t floppysize=0;
        uint32_t rombytesize_1=0;
        uint32_t rombytesize_2=0;
        uint8_t drive = 'A';
        std::string cart_cmd="";
        Bitu max_seg;

        /* IBM PC:
         *    CS:IP = 0000:7C00     Load = 07C0:0000
         *    SS:SP = 0030:0100     (confirmed from IBM PC, XT, PCjr BIOS source code)
         *
         * PC-98:
         *    CS:IP = 1FC0:0000     Load = 1FC0:0000
         *    SS:SP = 0030:00D8
         *
         * Reportedly PC-98 will load to 1FE0:0000 when booting the 1.44MB format (512 bytes per sector).
         * Note that 0x1FC0:0000 leaves enough room for the 1024 bytes per sector format of PC-98.
         */
        Bitu stack_seg=0x0030;
        Bitu load_seg;//=IS_PC98_ARCH ? 0x1FC0 : 0x07C0;

        if (MEM_ConventionalPages() > 0x9C)
            max_seg = 0x9C00;
        else
            max_seg = MEM_ConventionalPages() << (12 - 4);

        if ((stack_seg+0x20) > max_seg)
            stack_seg = max_seg - 0x20;

        /* if booting El Torito, the drive specified must be a CD-ROM drive */
        if (!el_torito.empty()) {
            //get el-torito floppy from cdrom mounted at drive letter el_torito_cd_drive
            char el_torito_cd_drive = toupper(el_torito[0]);
            if (el_torito_cd_drive < 'A' || el_torito_cd_drive > 'Z') {
                printError();
                return;
            }

            if (IS_PC98_ARCH) {
                /* PC-98 doesn't have a bootable CD-ROM specification... does it?
                 * By the time that became common the NEC basically switched to
                 * making IBM PC-AT compatible Windows 95 systems anyway. */
                printError();
                return;
            }

            drive = 0;
            if (!cmd->GetCount()) {
                drive = 'A' + (dos_kernel_disabled?26:DOS_GetDefaultDrive());
            }
            else if (cmd->GetCount() == 1) {
                cmd->FindCommand(1, temp_line);
                if (temp_line.length()==2&&toupper(temp_line[0])>='A'&&toupper(temp_line[0])<='Z'&&temp_line[1]==':') {
                    drive = toupper(temp_line[0]);
               }
            }
            else {
                printError();
                return;
            }

            /* must be valid drive letter, C to Z */
            if (!isalpha(el_torito_cd_drive) || el_torito_cd_drive < 'C') {
                WriteOut(MSG_Get("PROGRAM_ELTORITO_LETTER"));
                return;
            }

            /* drive must not exist (as a hard drive) */
            if (imageDiskList[el_torito_cd_drive - 'A'] != NULL) {
                WriteOut(MSG_Get("PROGRAM_ELTORITO_DRIVE_EXISTS"));
                return;
            }

            bool GetMSCDEXDrive(unsigned char drive_letter, CDROM_Interface **_cdrom);

            /* get the CD-ROM drive */
            CDROM_Interface *src_drive = NULL;
            if (!GetMSCDEXDrive(el_torito_cd_drive - 'A', &src_drive)) {
                WriteOut(MSG_Get("PROGRAM_ELTORITO_NOT_CDDRIVE"));
                return;
            }

            /* "No emulation" boot is the only mode supported at this time.
             * For floppy emulation boot, use IMGMOUNT and then boot the emulated floppy drive. */
            if (el_torito_mode != "noemu") {
                WriteOut(MSG_Get("PROGRAM_BOOT_UNSUPPORTED"));
                src_drive->Release();
                return;
            }

            unsigned char entries[2048], *entry, ent_num = 0;
            int header_platform = -1, header_count = 0;
            bool header_final = false;
            int header_more = -1;

            /* Okay. Step #1: Scan the volume descriptors for the Boot Record. */
            unsigned long el_torito_base = 0, boot_record_sector = 0, el_torito_rba = (~0ul), el_torito_load_segment = 0, el_torito_sectors = 0/*VIRTUAL SECTORS*/;
	    unsigned char el_torito_mediatype = 0;
            if (!ElTorito_ScanForBootRecord(src_drive, boot_record_sector, el_torito_base)) {
                WriteOut(MSG_Get("PROGRAM_ELTORITO_NO_BOOT_RECORD"));
                src_drive->Release();
                return;
            }

	    LOG_MSG("El Torito looking for mode '%s'",el_torito_mode.c_str());
            LOG_MSG("El Torito emulation: Found ISO 9660 Boot Record in sector %lu, pointing to sector %lu\n",
                boot_record_sector, el_torito_base);

            /* Step #2: Parse the records. Each one is 32 bytes long */
            if (!src_drive->ReadSectorsHost(entries, false, el_torito_base, 1)) {
                WriteOut(MSG_Get("PROGRAM_ELTORITO_ENTRY_UNREADABLE"));
                src_drive->Release();
                return;
            }

            /* for more information about what this loop is doing, read:
             * http://download.intel.com/support/motherboards/desktop/sb/specscdrom.pdf
             */
            for (ent_num = 0; ent_num < (2048 / 0x20); ent_num++) {
                    entry = entries + (ent_num * 0x20);

                    if (memcmp(entry, "\0\0\0\0""\0\0\0\0""\0\0\0\0""\0\0\0\0""\0\0\0\0""\0\0\0\0""\0\0\0\0""\0\0\0\0", 32) == 0)
                            break;

                    if (entry[0] == 0x01/*header*/) {
                            if (!ElTorito_ChecksumRecord(entry)) {
                                    LOG_MSG("Warning: El Torito checksum error in header(0x01) entry\n");
                                    continue;
                            }

                            if (header_count != 0) {
                                    LOG_MSG("Warning: El Torito has more than one Header/validation entry\n");
                                    continue;
                            }

                            if (header_final) {
                                    LOG_MSG("Warning: El Torito has an additional header past the final header\n");
                                    continue;
                            }

                            header_more = -1;
                            header_platform = entry[1];
                            LOG_MSG("El Torito entry: first header platform=0x%02x\n", header_platform);
                            header_count++;
                    }
                    else if (entry[0] == 0x90/*header, more follows*/ || entry[0] == 0x91/*final header*/) {
                            if (header_final) {
                                    LOG_MSG("Warning: El Torito has an additional header past the final header\n");
                                    continue;
                            }

                            header_final = (entry[0] == 0x91);
                            header_more = (int)(((unsigned int)entry[2]) + (((unsigned int)entry[3]) << 8u));
                            header_platform = entry[1];
                            LOG_MSG("El Torito entry: first header platform=0x%02x more=%u final=%u\n", header_platform, header_more, header_final);
                            header_count++;
                    }
                    else {
                            if (header_more == 0) {
                                    LOG_MSG("El Torito entry: Non-header entry count expired, ignoring record 0x%02x\n", entry[0]);
                                    continue;
                            }
                            else if (header_more > 0) {
                                    header_more--;
                            }

                            if (entry[0] == 0x44) {
                                    LOG_MSG("El Torito entry: ignoring extension record\n");
                            }
                            else if (entry[0] == 0x00/*non-bootable*/) {
                                    LOG_MSG("El Torito entry: ignoring non-bootable record\n");
                            }
                            else if (entry[0] == 0x88/*bootable*/) {
                                    if (header_platform == 0x00/*x86*/) {
                                            unsigned char mediatype = entry[1] & 0xF;
                                            unsigned short load_segment = ((unsigned int)entry[2]) + (((unsigned int)entry[3]) << 8);
                                            unsigned char system_type = entry[4];
                                            unsigned short sector_count = ((unsigned int)entry[6]) + (((unsigned int)entry[7]) << 8);
                                            unsigned long load_rba = ((unsigned int)entry[8]) + (((unsigned int)entry[9]) << 8) +
                                                    (((unsigned int)entry[10]) << 16) + (((unsigned int)entry[11]) << 24);

                                            LOG_MSG("El Torito entry: bootable x86 record mediatype=%u load_segment=0x%04x "
                                                            "system_type=0x%02x sector_count=%u load_rba=%lu\n",
                                                            mediatype, load_segment, system_type, sector_count, load_rba);

					    /* already chose one, ignore */
					    if (el_torito_rba != ~0UL)
						    continue;

                                            if ((mediatype == 0 && el_torito_mode == "noemu")) {
                                                    el_torito_rba = load_rba;
                                                    el_torito_mediatype = mediatype;
                                                    el_torito_load_segment = (load_segment != 0) ? load_segment : 0x7C0;
                                                    el_torito_sectors = sector_count; /* VIRTUAL EMULATED sectors not CD-ROM SECTORS */
                                            }
                                    }
                                    else {
                                            LOG_MSG("El Torito entry: ignoring bootable non-x86 (platform_id=0x%02x) record\n", header_platform);
                                    }
                            }
                            else {
                                    LOG_MSG("El Torito entry: ignoring unknown record ID %02x\n", entry[0]);
                            }
                    }
            }

            if (el_torito_rba == (~0ul) || el_torito_sectors == 0) {
                    WriteOut(MSG_Get("PROGRAM_ELTORITO_BOOTABLE_SECTION"));
                    return;
            }

            LOG_MSG("Using: rba=%lu virt-sectors=%lu load=0x%lx mediatype=%u",
                    (unsigned long)el_torito_rba,
                    (unsigned long)el_torito_sectors,
                    (unsigned long)el_torito_load_segment,
                    el_torito_mediatype);

	    load_seg = el_torito_load_segment;

            /* round up to CD-ROM sectors and read */
            unsigned int bootcdsect = (el_torito_sectors + 3u) / 4u; /* 4 512-byte sectors per CD-ROM sector */
            if (bootcdsect == 0) bootcdsect = 1;

            /* load the boot sector and set the load location so sdlmain.cpp can load it into memory AFTER DOS kernel shutdown */
            boot_code_image_load_to = (PhysPt)(load_seg << 4u);
            boot_code_image.resize(bootcdsect * 2048u);

            for (unsigned int s=0;s < bootcdsect;s++) {
                if (!src_drive->ReadSectorsHost(boot_code_image.data() + (s*2048u), false, el_torito_rba+s, 1)) {
                    WriteOut(MSG_Get("PROGRAM_ELTORITO_BOOTSECTOR"));
                    src_drive->Release();
                    return;
                }
            }

            /* signal INT 13h to emulate a CD-ROM drive El Torito "no emulation" style */
            assert(INT13_ElTorito_cdrom == NULL);
            INT13_ElTorito_IDEInterface = -1;
            INT13_ElTorito_NoEmuDriveNumber = 0x90;
            INT13_ElTorito_NoEmuCDROMDrive = el_torito_cd_drive;
            (INT13_ElTorito_cdrom = src_drive)->Addref();
            src_drive->Release();

            /* this is required if INT 13h extensions are to correctly report what IDE controller the drive is connected to and master/slave */
            {
                int x = IDE_MatchCDROMDrive(el_torito_cd_drive);
                if (x >= 0) INT13_ElTorito_IDEInterface = (char)x;
                LOG_MSG("CD-ROM drive IDE interface number %d",INT13_ElTorito_IDEInterface);
            }

            SegSet16(cs, load_seg);
            SegSet16(ds, 0);
            SegSet16(es, 0);
            reg_ip = 0;
            reg_ebx = 0;
            reg_esp = 0x100;
            /* set up stack at a safe place */
            SegSet16(ss, (uint16_t)stack_seg);
            reg_esi = 0;
            reg_ecx = 0;
            reg_ebp = 0;
            reg_eax = 0;
            /* ISOLINUX clearly assumes DL at entry contains the drive number and at no point from entry to INT 13h does it change the contents of DX */
            reg_edx = INT13_ElTorito_NoEmuDriveNumber;
#ifdef __WIN32__
            // let menu know it boots
            menu.boot=true;
#endif
            bootguest=false;
            bootdrive=drive-65;

            boot_code_image_stack_ss = stack_seg;
            boot_code_image_stack_sp = reg_esp;

            /* forcibly exit the shell, the DOS kernel, and anything else by throwing an exception */
            throw int(2);

            return;
        }
        FILE* usefile;
        auto loadDiskImage = [&](const std::string& name, size_t index) {
            uint32_t rombytesize = 0;
            bool readonly = wpcolon && name.length() > 1 && name[0] == ':';

            if(!quiet)
                WriteOut(MSG_Get("PROGRAM_BOOT_IMAGE_OPEN"),
                    readonly ? name.c_str() + 1 : name.c_str());

            usefile = getFSFile(name.c_str(), &floppysize, &rombytesize);
            if(!usefile) {
                if(!quiet)
                    WriteOut(MSG_Get("PROGRAM_BOOT_IMAGE_NOT_OPEN"),
                        readonly ? name.c_str() + 1 : name.c_str());
                return false;
            }

            char hdr[256];
            fseeko64(usefile, 0L, SEEK_SET);
            if(fread(hdr, 256, 1, usefile) != 1)
                return false;

            const char* ext = strrchr(name.c_str(), '.');
            const char* fname = readonly ? name.c_str() + 1 : name.c_str();

            if(newDiskSwap[index]) {
                newDiskSwap[index]->Release();
                newDiskSwap[index] = nullptr;
            }

            if(ext && !strcasecmp(ext, ".d88"))
                newDiskSwap[index] = new imageDiskD88(usefile, fname, floppysize, false);
            else if(!memcmp(hdr, "TD\0", 3))
                newDiskSwap[index] = new imageDiskTeledisk(usefile, fname, floppysize, false);
            else if(!memcmp(hdr, "VFD1.", 5))
                newDiskSwap[index] = new imageDiskVFD(usefile, fname, floppysize, false);
            else if(!memcmp(hdr, "T98FDDIMAGE.R0\0\0", 16))
                newDiskSwap[index] = new imageDiskNFD(usefile, fname, floppysize, false, 0);
            else if(!memcmp(hdr, "T98FDDIMAGE.R1\0\0", 16))
                newDiskSwap[index] = new imageDiskNFD(usefile, fname, floppysize, false, 1);
            else
                newDiskSwap[index] = new imageDisk(usefile, fname, rombytesize, rombytesize > 2880 * 1024);

            if(newDiskSwap[index]) {
                newDiskSwap[index]->Addref();
                if(index == 0 && usefile_1 == NULL) {
                    usefile_1 = usefile;
                    rombytesize_1 = rombytesize;
                }
                else if(usefile_2 == NULL) {
                    usefile_2 = usefile;
                    rombytesize_2 = rombytesize;
                }
                return true;
            }
            else return false;
        };

        int image_count = 0; // number of disk images loaded from command line
        i = 0;               // number of command line arguments processed
        if(!cmd->GetCount()) {
            /* No drives or images specified */
            if (Drives[0] && !strncmp(Drives[0]->GetInfo(), "fatDrive ", 9)) {
                drive = 'A';
            }
            else if (Drives[2] && !strncmp(Drives[2]->GetInfo(), "fatDrive ", 9)){
                drive = 'C';
            }
            else if(Drives[3] && !strncmp(Drives[3]->GetInfo(), "fatDrive ", 9)) {
                drive = 'D';
            }
            else {
                printError();
                return;
            }
            i++;
        }
        else if(cmd->GetCount() == 1) {
            cmd->FindCommand(1, temp_line);

            if(temp_line.length() == 2 && isalpha(temp_line[0]) && temp_line[1] == ':') {
                /* Drive specified */
                drive = toupper(temp_line[0]);
                if((drive != 'A') && (drive != 'C') && (drive != 'D')) {
                    printError();
                    return;
                }
            }
            else if(temp_line.length() == 2 && ((temp_line == "/?") || (temp_line == "-?"))) {
                printError();
                return;
            }
            else if(temp_line.length() == 1 && isdigit(temp_line[0])) {
                /* Drive number specified */
                if(temp_line[0] == '0') drive = 'A';
                else if(temp_line[0] == '2') drive = 'C';
            }
            else {
                /* Single image specified */
                uint32_t rombytesize = 0;
                FILE* testfile = getFSFile(temp_line.c_str(), &floppysize, &rombytesize);
                if(testfile) {
                    fclose(testfile);
                    std::string mount_string;
                    if(floppysize <= 2880) {
                        if(Drives[0]) {
                            WriteOut(MSG_Get("PROGRAM_BOOT_IMAGE_MOUNTED"));
                            return;
                        }
                        drive = 'A';
                        loadDiskImage(temp_line, image_count);
                    }
                    else {
                        if(Drives[2]){
                            if(!strncmp(Drives[2]->GetInfo(), "fatDrive ", 9)) {
                                WriteOut("Hard drive image already mounted\n");
                                return;
                            }
                            runImgmount("c -u");
                        }
                        drive = 'C';
                        mount_string = "2 \"" + temp_line + "\"";
                        runImgmount(mount_string.c_str()); // loadDiskImage() doesn't work well for hard disks
                    }
                    image_count++;
                }
                else {
                    WriteOut("BOOT: Failed to open disk image\n");
                    return;
                }
            }
            i++;
        }

        while(i < cmd->GetCount()) {
            if(cmd->FindCommand((unsigned int)(i + 1), temp_line)) {
                if((temp_line == "/?") || (temp_line == "-?")) {
                    printError();
                    return;
                }
                if((temp_line == "-l") || (temp_line == "-L")) {
                    /* Specifying drive... next argument then is the drive */
                    i++;
                    if(cmd->FindCommand((unsigned int)(i + 1), temp_line)) {
                        if(temp_line.length() != 1) {
                            printError(); /* Syntax error: invalid drive letter */
                            return;
                        }
                        if(temp_line[0] >= '0' && temp_line[0] <= '9')
                            drive = 'A' + temp_line[0] - '0';
                        else if (isalpha(temp_line[0]))
                            drive = toupper(temp_line[0]);
                        else {
                            printError(); /* Syntax error: invalid drive letter */
                            return;
                        }
                    }
                    else {
                        printError(); /* DOSBox-X ignores -l option, but print error on syntax errors */
                        return;
                    }
                    i++;
                    continue;
                }

                if((temp_line == "-e") || (temp_line == "-E")) {
                    /* Command mode for PCJr cartridges */
                    i++;
                    if(cmd->FindCommand((unsigned int)(i + 1), temp_line)) {
                        for(size_t ct = 0; ct < temp_line.size(); ct++) temp_line[ct] = toupper(temp_line[ct]);
                        cart_cmd = temp_line;
                    }
                    else {
                        printError();
                        return;
                    }
                    i++;
                    continue;
                }

                if(image_count >= MAX_SWAPPABLE_DISKS) {
                    return; //TODO give a warning.
                }
                loadDiskImage(temp_line, image_count);
                if(!newDiskSwap[image_count]) {
                    WriteOut("BOOT: Failed to open disk image\n");
                    return;
                }

                if(image_count == 0 && newDiskSwap[0]) {
                    if(newDiskSwap[0]->diskSizeK <= 2880) {
                        if(Drives[0]) {
                            newDiskSwap[0]->Release();
                            newDiskSwap[0] = nullptr;
                            WriteOut(MSG_Get("PROGRAM_BOOT_IMAGE_MOUNTED"));
                            return;
                        }
                        else {
                            drive = 'A';
                        }
                    }
                    else {
                        if(Drives[2]) {
                            newDiskSwap[0]->Release();
                            newDiskSwap[0] = nullptr;
                            if(!strncmp(Drives[2]->GetInfo(), "fatDrive ", 9)) {
                                WriteOut("Hard drive image already mounted\n");
                                return;
                            }
                            runImgmount("c -u");
                        }
                        drive = 'C';
                        std::string mount_string = "2 \"" + temp_line + "\"";
                        runImgmount(mount_string.c_str());
                    }
                }
                else if(newDiskSwap[image_count]) {
                    if(drive == 'C') {
                        WriteOut("Can't create swap list for hard disk images.\n");
                        return;
                    }
                    else if(newDiskSwap[image_count]->diskSizeK > 2880) {
                        newDiskSwap[image_count]->Release();
                        newDiskSwap[image_count] = nullptr;
                        WriteOut("Not a floppy image.\n");
                        return;
                    }
                }
                image_count++;
            }
            i++;
        }

        if(image_count > 1) {
            drive = 'A';
            /* if more than one image is given, then this drive becomes the focus of the swaplist */
            if(swapInDisksSpecificDrive >= 0 && swapInDisksSpecificDrive != (drive - 65)) {
                if(!quiet) WriteOut(MSG_Get("PROGRAM_BOOT_SWAP_ALREADY"));
                return;
            }
            swapInDisksSpecificDrive = 0;

            /* transfer to the diskSwap array */
            for(auto si = 0; si < MAX_SWAPPABLE_DISKS; si++) {
                if(diskSwap[si]) {
                    diskSwap[si]->Release();
                    diskSwap[si] = nullptr;
                }
                diskSwap[si] = newDiskSwap[si];
                newDiskSwap[si] = nullptr;
            }

            swapPosition = 0;
            swapInDisks(-1);
        }
        else {
            if(newDiskSwap[0] && newDiskSwap[0]->diskimg) { // only one image specified
                imageDiskList[drive - 65] = newDiskSwap[0];
                newDiskSwap[0] = nullptr;
            }
            else if(drive == 0 || !imageDiskList[drive - 65]) {
                WriteOut("BOOT: Failed to open disk image\n");
                return;
            }
        }

        if(imageDiskList[drive-65]==NULL) {
            if (!quiet) WriteOut(MSG_Get("PROGRAM_BOOT_UNABLE"), drive);
            return;
        }

        // .D88 images come from PC-88 which usually means the boot sector is full
        // of Z80 executable code, therefore it's very unlikely the boot sector will
        // work with our x86 emulation!
        //
        // If the user is REALLY REALLY SURE they want to try executing Z80 bootsector
        // code as x86, they're free to use --force.
        //
        // However PC-98 games are also distributed as .D88 images and therefore
        // we probably CAN boot the image.
        //
        // It depends on the fd_type field of the image.
        bool PC88_CanBoot(unsigned int drive);
        if (!force && PC88_CanBoot(drive-65u)) {
            void PC88_RequestBoot(unsigned int drive);
            bool PC88_HasROM(void);
            if (!PC88_HasROM()) {
                if (!quiet) WriteOut(MSG_Get("PROGRAM_BOOT_PC88_ROM"));
                return;
            }
            if (!quiet) WriteOut(MSG_Get("PROGRAM_BOOT_PC88"),drive);
            PC88_RequestBoot(drive-65u);
            boot_code_image.clear();
            bootguest=false;
            bootdrive=drive-65;
            RunningProgram = "PC-88";
            /* leaves the shell and the DOS kernel. The PC-88 starts at VM_EVENT_GUEST_OS_BOOT */
            throw int(2);
        }
        if (!force && imageDiskList[drive-65]->class_id == imageDisk::ID_D88) {
            if (reinterpret_cast<imageDiskD88*>(imageDiskList[drive-65])->fd_type_major == imageDiskD88::DISKTYPE_2D) {
                if (!quiet) WriteOut(MSG_Get("PROGRAM_BOOT_IS_PC88"));
                return;
            }
        }


        bootSector bootarea;

        if (imageDiskList[drive-65]->getSectSize() > sizeof(bootarea)) {
            if (!quiet) WriteOut(MSG_Get("PROGRAM_BOOT_BPS_TOOLARGE"));
            return;
        }

        /* clear the disk change flag.
         * Most OSes don't expect the disk change error signal when they first boot up */
        imageDiskChange[drive-65] = false;

        bool has_read = false;
        bool pc98_sect128 = false;
        unsigned int bootsize = imageDiskList[drive-65]->getSectSize();

        if (!has_read && IS_PC98_ARCH && drive < 'C') {
            /* this may be one of those odd FDD images where track 0, head 0 is all 128-byte sectors
             * and the rest of the disk is 256-byte sectors. */
            if (imageDiskList[drive - 65]->Read_Sector(0, 0, 1, (uint8_t *)&bootarea, 128) == Int13Status::NoError &&
                imageDiskList[drive - 65]->Read_Sector(0, 0, 2, (uint8_t *)&bootarea + 128, 128) == Int13Status::NoError &&
                imageDiskList[drive - 65]->Read_Sector(0, 0, 3, (uint8_t *)&bootarea + 256, 128) == Int13Status::NoError &&
                imageDiskList[drive - 65]->Read_Sector(0, 0, 4, (uint8_t *)&bootarea + 384, 128) == Int13Status::NoError) {
                LOG_MSG("First sector is 128 byte/sector. Booting from first four sectors.");
                has_read = true;
                bootsize = 512; // 128 x 4
                pc98_sect128 = true;
            }
        }

        if (!has_read && IS_PC98_ARCH && drive < 'C') {
            /* another nonstandard one with track 0 having 256 bytes/sector while the rest have 1024 bytes/sector */
            if (imageDiskList[drive - 65]->Read_Sector(0, 0, 1, (uint8_t *)&bootarea,       256) == Int13Status::NoError &&
                imageDiskList[drive - 65]->Read_Sector(0, 0, 2, (uint8_t *)&bootarea + 256, 256) == Int13Status::NoError &&
                imageDiskList[drive - 65]->Read_Sector(0, 0, 3, (uint8_t *)&bootarea + 512, 256) == Int13Status::NoError &&
                imageDiskList[drive - 65]->Read_Sector(0, 0, 4, (uint8_t *)&bootarea + 768, 256) == Int13Status::NoError) {
                LOG_MSG("First sector is 256 byte/sector. Booting from first two sectors.");
                has_read = true;
                bootsize = 1024; // 256 x 4
                pc98_sect128 = true;
            }
        }

        /* NTS: Load address is 128KB - sector size */
        if (loadseg_user > 0) { /* Some PC-98 games have floppy boot code that suggests the boot segment isn't always 0x1FC0 like PC-9821 hardware does? */
            load_seg=(unsigned int)loadseg_user;
        }
        else {
            unsigned int max_seg = std::min((unsigned int)(MEM_ConventionalPages()*(4096u/16u)/*pages to paragraphs*/),0xC000u);
            if (IS_PC98_ARCH)
                load_seg=std::min(max_seg,0x2000u/*128KB mark*/) - (bootsize/16U); /* normally 0x1FC0 (1024 byte/sector) or 0x1FE0 (512 byte/sector) */
            else
                load_seg=std::min(max_seg,0x800u/*32KB mark*/) - 0x40u/*1KB*/; /* normally 0x07C0 */
        }

        if (!has_read) {
            if (imageDiskList[drive - 65]->Read_Sector(0, 0, 1, (uint8_t *)&bootarea) != Int13Status::NoError) {
                if (!quiet) WriteOut(MSG_Get("PROGRAM_BOOT_DRIVE_READERROR"));
                return;
            }
        }

        Bitu pcjr_hdr_length = 0;
        uint8_t pcjr_hdr_type = 0; // not a PCjr cartridge
        if ((bootarea.rawdata[0]==0x50) && (bootarea.rawdata[1]==0x43) && (bootarea.rawdata[2]==0x6a) && (bootarea.rawdata[3]==0x72)) {
            pcjr_hdr_type = 1; // JRipCart
            pcjr_hdr_length = 0x200;
        } else if ((bootarea.rawdata[56]==0x50) && (bootarea.rawdata[57]==0x43) && (bootarea.rawdata[58]==0x4a) && (bootarea.rawdata[59]==0x52)) {
            pcjr_hdr_type = 2; // PCJRCart
            pcjr_hdr_length = 0x80;
        }

        if (pcjr_hdr_type > 0) {
            if (machine!=MCH_PCJR&&!quiet) WriteOut(MSG_Get("PROGRAM_BOOT_CART_WO_PCJR"));
            else {
                uint8_t rombuf[65536];
                Bits cfound_at=-1;
                if (cart_cmd!="") {
                    /* read cartridge data into buffer */
                    fseek(usefile_1, (long)pcjr_hdr_length, SEEK_SET);
                    size_t readResult = fread(rombuf, 1, rombytesize_1-pcjr_hdr_length, usefile_1);
                    if (readResult != rombytesize_1 - pcjr_hdr_length) {
                        LOG(LOG_IO, LOG_ERROR) ("Reading error in Run\n");
                        return;
                    }

                    char cmdlist[1024];
                    cmdlist[0]=0;
                    Bitu ct=6;
                    Bits clen=rombuf[ct];
                    char buf[257];
                    if (cart_cmd=="?") {
                        while (clen!=0) {
                            safe_strncpy(buf,(char*)&rombuf[ct+1],clen);
                            buf[clen]=0;
                            upcase(buf);
                            strcat(cmdlist," ");
                            strcat(cmdlist,buf);
                            ct+=1u+(Bitu)clen+3u;
                            if (ct>sizeof(cmdlist)) break;
                            clen=rombuf[ct];
                        }
                        if (ct>6) {
                            if (!quiet) WriteOut(MSG_Get("PROGRAM_BOOT_CART_LIST_CMDS"),cmdlist);
                        } else {
                            if (!quiet) WriteOut(MSG_Get("PROGRAM_BOOT_CART_NO_CMDS"));
                        }
                        for(Bitu dct=0;dct<MAX_SWAPPABLE_DISKS;dct++) {
                            if(diskSwap[dct]!=NULL) {
                                diskSwap[dct]->Release();
                                diskSwap[dct]=NULL;
                            }
                        }
                        //fclose(usefile_1); //delete diskSwap closes the file
                        return;
                    } else {
                        while (clen!=0) {
                            safe_strncpy(buf,(char*)&rombuf[ct+1],clen);
                            buf[clen]=0;
                            upcase(buf);
                            strcat(cmdlist," ");
                            strcat(cmdlist,buf);
                            ct+=1u+(Bitu)clen;

                            if (cart_cmd==buf) {
                                cfound_at=(Bits)ct;
                                break;
                            }

                            ct+=3;
                            if (ct>sizeof(cmdlist)) break;
                            clen=rombuf[ct];
                        }
                        if (cfound_at<=0) {
                            if (ct>6) {
                                if (!quiet) WriteOut(MSG_Get("PROGRAM_BOOT_CART_LIST_CMDS"),cmdlist);
                            } else {
                                if (!quiet) WriteOut(MSG_Get("PROGRAM_BOOT_CART_NO_CMDS"));
                            }
                            for(Bitu dct=0;dct<MAX_SWAPPABLE_DISKS;dct++) {
                                if(diskSwap[dct]!=NULL) {
                                    diskSwap[dct]->Release();
                                    diskSwap[dct]=NULL;
                                }
                            }
                            //fclose(usefile_1); //Delete diskSwap closes the file
                            return;
                        }
                    }
                }

                void PreparePCJRCartRom(void);
                PreparePCJRCartRom();

                if (usefile_1==NULL) return;

                uint32_t sz1,sz2;
                FILE *tfile = getFSFile("system.rom", &sz1, &sz2, true);
                if (tfile!=NULL) {
                    fseek(tfile, 0x3000L, SEEK_SET);
                    uint32_t drd=(uint32_t)fread(rombuf, 1, 0xb000, tfile);
                    if (drd==0xb000) {
                        for(i=0;i<0xb000;i++) phys_writeb((PhysPt)(0xf3000+i),rombuf[i]);
                        MEM_CodeWritten(0xf3000,0xb000);
                    }
                    fclose(tfile);
                }

                if (usefile_2!=NULL) {
                    unsigned int romseg_pt=0;

                    fseek(usefile_2, 0x0L, SEEK_SET);
                    size_t readResult = fread(rombuf, 1, pcjr_hdr_length, usefile_2);
                    if (readResult != pcjr_hdr_length) {
                        LOG(LOG_IO, LOG_ERROR) ("Reading error in Run\n");
                        return;
                    }

                    if (pcjr_hdr_type == 1) {
                        romseg_pt=host_readw(&rombuf[0x1ce]);
                    } else {
                        fseek(usefile_2, 0x61L, SEEK_SET);
                        int scanResult = fscanf(usefile_2, "%4x", &romseg_pt);
                        if (scanResult == 0) {
                            LOG(LOG_IO, LOG_ERROR) ("Scanning error in Run\n");
                            return;
                        }
                    }
                    /* read cartridge data into buffer */
                    fseek(usefile_2, (long)pcjr_hdr_length, SEEK_SET);
                    readResult = fread(rombuf, 1, rombytesize_2-pcjr_hdr_length, usefile_2);
                    if (readResult != rombytesize_2 - pcjr_hdr_length) {
                        LOG(LOG_IO, LOG_ERROR) ("Reading error in Run\n");
                        return;
                    }
                    //fclose(usefile_2); //usefile_2 is in diskSwap structure which should be deleted to close the file

                    /* write cartridge data into ROM */
                    for(i=0;i<rombytesize_2-pcjr_hdr_length;i++) phys_writeb((PhysPt)((romseg_pt<<4)+i),rombuf[i]);
                    MEM_CodeWritten((PhysPt)(romseg_pt<<4),rombytesize_2-pcjr_hdr_length);
                }

                unsigned int romseg=0;

                fseek(usefile_1, 0x0L, SEEK_SET);
                size_t readResult = fread(rombuf, 1, pcjr_hdr_length, usefile_1);
                if (readResult != pcjr_hdr_length) {
                    LOG(LOG_IO, LOG_ERROR) ("Reading error in Run\n");
                    return;
                }

                if (pcjr_hdr_type == 1) {
                    romseg=host_readw(&rombuf[0x1ce]);
                } else {
                    fseek(usefile_1, 0x61L, SEEK_SET);
                    int scanResult = fscanf(usefile_1, "%4x", &romseg);
                    if (scanResult == 0) {
                        LOG(LOG_IO, LOG_ERROR) ("Scanning error in Run\n");
                        return;
                    }
                }
                /* read cartridge data into buffer */
                fseek(usefile_1,(long)pcjr_hdr_length, SEEK_SET);
                readResult = fread(rombuf, 1, rombytesize_1-pcjr_hdr_length, usefile_1);
                if (readResult != rombytesize_1 - pcjr_hdr_length) {
                    LOG(LOG_IO, LOG_ERROR) ("Reading error in Run\n");
                    return;
                }

                //fclose(usefile_1); //usefile_1 is in diskSwap structure which should be deleted to close the file
                /* write cartridge data into ROM */
                for(i=0;i<rombytesize_1-pcjr_hdr_length;i++) phys_writeb((PhysPt)((romseg<<4)+i),rombuf[i]);
                MEM_CodeWritten((PhysPt)(romseg<<4),rombytesize_1-pcjr_hdr_length);

                //Close cardridges
                for(Bitu dct=0;dct<MAX_SWAPPABLE_DISKS;dct++) {
                    if(diskSwap[dct]!=NULL) {
                        diskSwap[dct]->Release();
                        diskSwap[dct]=NULL;
                    }
                }


                if (cart_cmd=="") {
                    uint32_t old_int18=mem_readd(0x60);
                    /* run cartridge setup */
                    SegSet16(ds,romseg);
                    SegSet16(es,romseg);
                    SegSet16(ss,0x8000);
                    reg_esp=0xfffe;
                    CALLBACK_RunRealFar(romseg,0x0003);

                    uint32_t new_int18=mem_readd(0x60);
                    if (old_int18!=new_int18) {
                        /* boot cartridge (int18) */
                        SegSet16(cs,RealSeg(new_int18));
                        reg_ip = RealOff(new_int18);
                    }
                } else {
                    if (cfound_at>0) {
                        /* run cartridge setup */
                        SegSet16(ds,dos.psp());
                        SegSet16(es,dos.psp());
                        CALLBACK_RunRealFar((uint16_t)romseg,(uint16_t)cfound_at);
                    }
                }
            }
        } else {
            if (max_seg < (IS_PC98_ARCH?0x2000:0x0800)) LOG(LOG_MISC,LOG_WARN)("Booting a guest OS with too small amount of RAM may not work correctly");

            /* Other versions of MS-DOS/PC-DOS have their own requirements about memory:
             *    - IBM PC-DOS 1.0/1.1: not too picky, will boot with as little as 32KB even though
             *                          it was intended for the average model with 64KB of RAM.
             *
             *    - IBM PC-DOS 2.1: requires at least 44KB of RAM. will crash on boot otherwise.
             *
             *    - MS-DOS 3.2: requires at least 64KB to boot without crashing, 80KB to make it
             *                  to the command line without halting at "configuration too big for
             *                  memory"*/

            /* TODO: Need a configuration option or a BOOT command option where the user can
             *       dictate where we put the stack: if we put it at 0x7000 or top of memory
             *       (default) or just below the boot sector, or... */

            if((bootarea.rawdata[0]==0) && (bootarea.rawdata[1]==0)) {
                if (!quiet) WriteOut(MSG_Get("PROGRAM_BOOT_UNABLE"), drive);
                return;
            }

            char msg[512] = {0};
            const uint8_t page=real_readb(BIOSMEM_SEG,BIOSMEM_CURRENT_PAGE);
            if (!dos_kernel_disabled && (convimg == 1 || (convertimg && convimg == -1))) {
                unsigned int drv = 2, nextdrv = 2;
                Section_prop *sec = static_cast<Section_prop *>(control->GetSection("dosbox"));
                int freeMB = sec->Get_int("convert fat free space"), timeout = sec->Get_int("convert fat timeout");
                for (unsigned int d=2;d<DOS_DRIVES+2;d++) {
                    if (d==DOS_DRIVES) drv=0;
                    else if (d==DOS_DRIVES+1) drv=1;
                    else drv=d;
                    if (Drives[drv] && strncmp(Drives[drv]->GetInfo(), "fatDrive ", 9) && strncmp(Drives[drv]->GetInfo(), "isoDrive ", 9)) {
                        if (drv==ZDRIVE_NUM && !static_cast<Section_prop *>(control->GetSection("dos"))->Get_bool("drive z convert fat")) continue;
                        while (imageDiskList[nextdrv]) nextdrv++;
                        if (nextdrv>=MAX_DISK_IMAGES) break;
                        if (quiet<2) {
                            size_t len = strlen(msg);
                            if (!len) {
                                strcat(msg, CURSOR_POS_COL(page)>0?"\r\n":"");
                                len = strlen(msg);
                            }
                            strcat(msg, "Converting drive ");
                            strcat(msg, std::string(1, 'A'+drv).c_str());
                            strcat(msg, ": to FAT...");
                            LOG_MSG("%s", msg+len);
                            strcat(msg, "\r\n");
                            if (!quiet) {
                                uint16_t s = (uint16_t)strlen(msg);
                                DOS_WriteFile(STDERR,(uint8_t*)msg,&s);
                                *msg = 0;
                            }
                        }
                        Overlay_Drive *od = dynamic_cast<Overlay_Drive*>(Drives[drv]);
                        imageDisk *imagedrv = new imageDisk(Drives[drv], drv, (convertro || Drives[drv]->readonly || (od && od->ovlreadonly)) ? 0 : freeMB, timeout);
                        if (imagedrv && imagedrv->ffdd) {
                            imageDiskList[nextdrv] = imagedrv;
                            imagedrv->Addref();
                            bool ide_slave = false;
                            signed char ide_index = -1;
                            IDE_Auto(ide_index,ide_slave);
                            IDE_Hard_Disk_Attach((signed char)ide_index, ide_slave, nextdrv);
                            updateDPT();
                        } else if (imagedrv)
                            delete imagedrv;
                    }
                }
            }

			if (quiet<2) {
				if (!strlen(msg)) strcat(msg, CURSOR_POS_COL(page)>0?"\r\n":"");
				strcat(msg, MSG_Get("PROGRAM_BOOT_BOOTING"));
				strcat(msg, std::string(1, drive).c_str());
				strcat(msg, "...\r\n");
				uint16_t s = (uint16_t)strlen(msg);
				DOS_WriteFile(STDERR,(uint8_t*)msg,&s);
			}
            if (IS_DOSV) {
                uint8_t mode = real_readb(BIOSMEM_SEG, BIOSMEM_CURRENT_MODE);
                if (mode == 3 || mode == 0x70 || mode == 0x72 || mode == 0x78) {
                    uint16_t oldax=reg_ax;
                    reg_ax = 0x12;
                    CALLBACK_RunRealInt(0x10);
                    reg_ax = oldax;
                }
            }

            /* If no floppy images are mounted on Drives A & B, mount an empty one. (requires -auto-floppy option) */
            if(auto_floppy) {
                if(!Drives[0]) runImgmount("0 empty");
                if(!Drives[1]) runImgmount("1 empty");
            }

            /* If no mounted CD-ROM drives are found, mount an empty CD-ROM drive to a non-occupied slot (requires -auto-cdrom option) */
            if(auto_cdrom) {
                int8_t ide_index = -1;
                bool ide_slave = false;

                /* Parse IDE Controllers for CDROM */
                bool isIDEControllerPresent(int8_t idx);
                for(i = 0; i < MAX_IDE_CONTROLLERS && ide_index < 0; i++) {
                    for(uint8_t j = 0; j < 2; j++) {
                        const bool master = (j == 0);

                        if(isIDEControllerPresent(i) &&
                            IDE_controller_occupied(i, master) &&
                            IDE_is_CDROM(i, master)) {
                            /* Found a mounted CD-ROM Drive */
                            ide_index = i;
                            ide_slave = !master;
                            break;
                        }
                    }
                }

                if(ide_index < 0) {
                    int8_t drive_index = 2;
                    for(drive_index = 2; drive_index < DOS_DRIVES; drive_index++) {
                        if(!Drives[drive_index]) {
                            const bool secondary_present = isIDEControllerPresent(1); // Secondary IDE controller is recommended for CD-ROM drives

                            if((secondary_present &&
                                IDE_controller_occupied(1, false)) ||
                                !secondary_present) {
                                /* Search for empty slot if IDE secondary master is already occupied */
                                IDE_Auto(ide_index, ide_slave);

                                if(ide_index < 0) {
                                    LOG_MSG("BOOT: No available IDE index for CD-ROM drive");
                                }
                            }
                            else {
                                /* Mount empty drive to IDE secondary master (recommended) */
                                ide_index = 1;
                                ide_slave = false;
                            }

                            if(ide_index >= 0) {
                                std::string mount_string =
                                    std::string(1, drive_index + 'A') +
                                    " empty -ide " +
                                    std::to_string(ide_index + 1) +
                                    (ide_slave ? "s" : "m")
                                    + " -t cdrom ";

                                //LOG_MSG("BOOT: imgmount command = [%s]", mount_string.c_str());

                                runImgmount(mount_string.c_str());
                                break;
                            }
                        }
                    }
                }
            }

            /* zero out DOS memory */
            if (!dos_kernel_disabled && zeromem) {
                unsigned int max_conv = (unsigned int)mem_readw(BIOS_MEMORY_SIZE) << 10u;
                if (max_conv > 0xC0000) max_conv = 0xC0000;

                //LOG(LOG_MISC,LOG_DEBUG)("XX %x",max_conv);
                PhysPt e = (PhysPt)max_conv;
                PhysPt b = IS_PC98_ARCH ? 0x600 : 0x501;

                if (b < e) {
                        LOG(LOG_MISC,LOG_DEBUG)("BOOT: Clearing DOS memory %x to %x",(unsigned int)b,(unsigned int)e);
                        for (PhysPt p=b;p < e;p++) phys_writeb(p,0);
                        MEM_CodeWritten(b,e - b);
                        b = e;
                }
            }

            /* load the boot sector and set the load location so sdlmain.cpp can load it into memory AFTER DOS kernel shutdown */
            boot_code_image_load_to = (PhysPt)(load_seg << 4u);
            boot_code_image.resize(bootsize);
            memcpy(boot_code_image.data(),bootarea.rawdata,bootsize);

            /* debug */
            LOG_MSG("Booting guest OS stack_seg=0x%04x load_seg=0x%04x\n",(int)stack_seg,(int)load_seg);
            RunningProgram = "Guest OS";

            /* the guest OS sees exactly the hard disk images that are attached */
            BIOS_UpdateHardDiskCount(true);

            /* INT 1Eh points at the BIOS diskette parameter table again, as after the POST. The DOS kernel
             * had pointed it at its copy in RAM (0000:0522), which the guest OS may overwrite. */
            if (!IS_PC98_ARCH) {
                extern PhysPt floppyparm0;
                if (floppyparm0 != 0) RealSetVec(0x1E,RealMake(floppyparm0 >> 4u,floppyparm0 & 0xFu));
            }

            /* The POST of a real BIOS seeks each floppy drive (to track 1 and back) to test it, and
             * a step pulse with a disk in the drive resets the disk change line. So when the guest
             * OS starts, a drive with a disk in it does not report a disk change, also when booting
             * from the hard disk. OS/2 2.0 booted from the hard disk otherwise saw a pending disk
             * change on every access to A: and gave up with "drive not ready". A drive with no disk
             * (or the "empty" swap entry) keeps reporting it, as on real hardware. */
            for (unsigned int fd = 0; fd < 2; fd++) {
                if (imageDiskList[fd] != NULL && imageDiskList[fd]->class_id != imageDisk::ID_EMPTY_DRIVE)
                    imageDiskChange[fd] = false;
            }

            if (drive == 'A' || drive == 'B') {
                FDC_AssignINT13Disk(drive - 'A');
                if (!IS_PC98_ARCH) {
                    incrementFDD();
                    updateFloppyDPT();
                }
            }

            /* NTS: IBM PC and PC-98 both use DMA channel 2 for the floppy, though according to
             *      Neko Project II source code, DMA 3 is used for the double density drives (but we don't emulate that yet) */
            /* create appearance of floppy drive DMA usage (Demon's Forge) */
            if (IS_PC98_ARCH) {
                GetDMAChannel(2)->tcount=true;
                GetDMAChannel(3)->tcount=true;
            }
            else {
                if (!IS_TANDY_ARCH && floppysize!=0) GetDMAChannel(2)->tcount=true;
            }

            /* standard method */
            if (IS_PC98_ARCH) {
                /* Based on a CPU register dump at boot time on a real PC-9821:
                 *
                 * DUMP:
                 *
                 * SP: 00D8 SS: 0030 ES: 1FE0 DS: 0000 CS: 1FE0 FL: 0246 BP: 0000
                 * DI: 055C SI: 1FE0 DX: 0001 CX: 0200 BX: 0200 AX: 0030 IP: 0000
                 *
                 * So:
                 *
                 * Stack at 0030:00D8
                 *
                 * CS:IP at load_seg:0000
                 *
                 * load_seg at 0x1FE0 which on the original 128KB PC-98 puts it at the top of memory
                 *
                 */
                SegSet16(cs, (uint16_t)load_seg);
                SegSet16(ds, 0x0000);
                SegSet16(es, (uint16_t)load_seg);
                reg_ip = 0;
                reg_ebx = 0x200;
                reg_esp = 0xD8;
                /* set up stack at a safe place */
                SegSet16(ss, (uint16_t)stack_seg);
                reg_esi = (uint32_t)load_seg;
                reg_ecx = 0x200;
                reg_ebp = 0;
                reg_eax = 0x30;
                reg_edx = 0x1;

                /* It seems 640x200 8-color digital mode is the state of the graphics hardware when the
                 * BIOS boots the OS, and some games like Ys II assume the hardware is in this state.
                 *
                 * If I am wrong, you can pass --pc98-640x400 as a command line option to disable this. */
                if (pc98_640x200) {
                    reg_eax = 0x4200;   // setup 640x200 graphics
                    reg_ecx = 0x8000;   // lower
                    CALLBACK_RunRealInt(0x18);
                }
                else {
                    reg_eax = 0x4200;   // setup 640x400 graphics
                    reg_ecx = 0xC000;   // full
                    CALLBACK_RunRealInt(0x18);
                }

                /* Some HDI images of Orange House games need this option because it assumes NEC MOUSE.COM
                 * behavior where mouse driver init and reset show the graphics layer. Unfortunately the HDI
                 * image uses QMOUSE which does not show the graphics layer. Use this option with those
                 * HDI images to make them playable anyway. */
                if (pc98_show_graphics) {
                    reg_eax = 0x4000;   // show graphics
                    CALLBACK_RunRealInt(0x18);
                }
                else {
                    reg_eax = 0x4100;   // hide graphics (normal state of graphics layer on startup). INT 33h emulation might have enabled it.
                    CALLBACK_RunRealInt(0x18);
                }

                /* PC-98 MS-DOS boot sector behavior suggests that the BIOS does a CALL FAR
                 * to the boot sector, and the boot sector can RETF back to the BIOS on failure. */
                CPU_Push16((uint16_t)(BIOS_bootfail_code_offset >> 4)); /* segment */
                CPU_Push16(BIOS_bootfail_code_offset & 0xF); /* offset */

                /* clear the text layer */
                for (i=0;i < (80*25*2);i += 2) {
                    mem_writew((PhysPt)(0xA0000+i),0x0000);
                    mem_writew((PhysPt)(0xA2000+i),0x00E1);
                }

                /* hide the cursor */
                void PC98_show_cursor(bool show);
                PC98_show_cursor(false);

                /* There is a byte at 0x584 that describes the boot drive + type.
                 * This is confirmed in Neko Project II source and by the behavior
                 * of an MS-DOS boot disk formatted by a PC-98 system.
                 *
                 * There are three values for three different floppy formats, and
                 * one for hard drives */
                uint32_t heads,cyls,sects,ssize;

                imageDiskList[drive-65]->Get_Geometry(&heads,&cyls,&sects,&ssize);

                uint8_t RDISK_EQUIP = 0; /* 488h (ref. PC-9800 Series Technical Data Book - BIOS 1992 page 233 */
                /* bits [7:4] = 640KB FD drives 3:0
                 * bits [3:0] = 1MB FD drives 3:0 */
                uint16_t disk_equip = 0, disk_equip_144 = 0;
                uint8_t scsi_equip = 0;

                /* FIXME: MS-DOS appears to be able to see disk image B: but only
                 *        if the disk format is the same, for some reason.
                 *
                 *        So, apparently you cannot put a 1.44MB image in drive A:
                 *        and a 1.2MB image in drive B: */

                for (i=0;i < 2;i++) {
                    if (imageDiskList[i] != NULL) {
                        /* 1MB FD units [3:0], 640KB FD units [7:4]. Bits [11:8] are the hard disk units
                         * (SASI/IDE, DA 80h-83h): N88-BASIC's DISK BASIC counts them as hard disks, and booters
                         * (anotgen, gaiflame) probe a hard disk for every bit set there */
                        disk_equip |= (0x0011u << i);
                        disk_equip_144 |= (1u << i);
                    }
                }

                for (i=0;i < 2;i++) {
                    if (imageDiskList[i+2] != NULL) {
                        scsi_equip |= (1u << i);

                        uint16_t m = 0x460u + ((uint16_t)i * 4u);

                        mem_writeb(m+0u,sects);
                        mem_writeb(m+1u,heads);
                        mem_writew(m+2u,(cyls & 0xFFFu) + (ssize == 512u ? 0x1000u : 0u) + (ssize == 1024u ? 0x2000u : 0) + 0x8000u/*NP2:hwsec*/);
                    }
                }

                mem_writew(0x55C,disk_equip);   /* disk equipment (drive 0 is present) */
                mem_writew(0x5AE,disk_equip_144);   /* disk equipment (drive 0 is present, 1.44MB) */
                mem_writeb(0x482,scsi_equip);
                mem_writeb(0x488,RDISK_EQUIP); /* RAM disk equip */
                /* Floppy mode bytes, 493h for the 1MB interface, 5CAh for the 640KB interface: bits [7:4]
                 * drives 3:0 80 cylinders, bits [3:0] drives 3:0 double sided, for 640KB media (INT 1Bh
                 * DA 1xh/7xh). The BIOS sets all drives at boot, and 5CBh to 96h (PC-9821 BIOS ROM). */
                mem_writeb(0x493,0xFF);
                mem_writeb(0x5CA,0xFF);
                mem_writeb(0x5CB,0x96);

                if (drive >= 'C') {
                    /* hard drive */
                    mem_writeb(0x584,0xA0/*type*/ + (drive - 'C')/*drive*/);
                }
                else if ((ssize == 1024 && heads == 2 && cyls == 77 && sects == 8) || pc98_sect128) {
                    mem_writeb(0x584,0x90/*type*/ + (drive - 65)/*drive*/); /* 1.2MB 3-mode */
                }
                else if (ssize == 512 && heads == 2 && cyls == 80 && sects == 18) {
                    mem_writeb(0x584,0x30/*type*/ + (drive - 65)/*drive*/); /* 1.44MB */
                }
                else {
                    // FIXME
                    LOG_MSG("PC-98 boot: Unable to determine boot drive type for ssize=%u heads=%u cyls=%u sects=%u. Guessing.",
                        ssize,heads,cyls,sects);

                    mem_writeb(0x584,(ssize < 1024 ? 0x30 : 0x90)/*type*/ + (drive - 65)/*drive*/);
                }
            }
            else {
                // Toshiba DOS bootloader checks the floppy disk drives running in the BIOS working area.
                if(IS_J3100) {
                    mem_writeb(BIOS_DRIVE_RUNNING, 0x01);
                    mem_writeb(BIOS_DISK_MOTOR_TIMEOUT, 10);
                }
                SegSet16(cs, 0);
                SegSet16(ds, 0);
                SegSet16(es, 0);
                reg_ip = (uint16_t)(load_seg<<4);
                reg_ebx = (uint32_t)(load_seg<<4); //Real code probably uses bx to load the image
                reg_esp = 0x100; /* NTS: From IBM PC BIOS source code: "STACK SEGMENT AT 30H; DW 128 DUP(?); TOS LABEL WORD; STACK ENDS" that means 0x80 WORDs */
                /* set up stack at a safe place */
                SegSet16(ss, (uint16_t)stack_seg);
                reg_esi = 0;
                reg_ecx = 1;
                reg_ebp = 0;
                reg_eax = 0;
                reg_edx = 0; //Head 0
                if (drive >= 'A' && drive <= 'B')
                    reg_edx += (unsigned int)(drive-'A');
                else if (drive >= 'C' && drive <= 'Z')
                    reg_edx += 0x80u+(unsigned int)(drive-'C');
            }
#ifdef __WIN32__
            // let menu know it boots
            menu.boot=true;
#endif
            bootguest=false;
            bootdrive=drive-65;

            boot_code_image_stack_ss = stack_seg;
            boot_code_image_stack_sp = reg_esp;

            /* forcibly exit the shell, the DOS kernel, and anything else by throwing an exception */
            throw int(2);
        }
    }
};

static void BOOT_ProgramStart(Program * * make) {
    *make=new BOOT;
}

void runBoot(const char *str) {
	BOOT boot(dos_kernel_disabled ? Program::prg_nopsp : 0);
	boot.cmd=new CommandLine("BOOT", str);
	boot.Run();
}

class LOADROM : public Program {
public:
    void Run(void) override {
		if (cmd->FindExist("-?", false) || cmd->FindExist("/?", false)) {
			WriteOut(MSG_Get("PROGRAM_LOADROM_HELP"));
			return;
		}

        if (!(cmd->FindCommand(1, temp_line))) {
            WriteOut(MSG_Get("PROGRAM_LOADROM_SPECIFY_FILE"));
            return;
        }

        uint8_t drive;
        char fullname[DOS_PATHLENGTH];
        localDrive* ldp=nullptr;
        if (!DOS_MakeName(DOS_QuotedWord(temp_line).c_str(),fullname,&drive)) {
            WriteOut(MSG_Get("PROGRAM_LOADROM_CANT_OPEN"));
            return;
        }

        try {
            /* try to read ROM file into buffer */
            ldp=dynamic_cast<localDrive*>(Drives[drive]);
            if(!ldp) return;

            FILE *tmpfile = ldp->GetSystemFilePtr(fullname, "rb");
            if(tmpfile == NULL) {
                WriteOut(MSG_Get("PROGRAM_LOADROM_CANT_OPEN"));
                return;
            }
            fseek(tmpfile, 0L, SEEK_END);
            if (ftell(tmpfile)>0x8000) {
                WriteOut(MSG_Get("PROGRAM_LOADROM_TOO_LARGE"));
                fclose(tmpfile);
                return;
            }
            fseek(tmpfile, 0L, SEEK_SET);
            uint8_t rom_buffer[0x8000];
            Bitu data_read = fread(rom_buffer, 1, 0x8000, tmpfile);
            fclose(tmpfile);

            /* try to identify ROM type */
            PhysPt rom_base = 0;
            if (data_read >= 0x4000 && rom_buffer[0] == 0x55 && rom_buffer[1] == 0xaa &&
                (rom_buffer[3] & 0xfc) == 0xe8 && strncmp((char*)(&rom_buffer[0x1e]), "IBM", 3) == 0) {

                if (!IS_EGAVGA_ARCH) {
                    WriteOut(MSG_Get("PROGRAM_LOADROM_INCOMPATIBLE"));
                    return;
                }
                rom_base = PhysMake(0xc000, 0); // video BIOS
            }
            else if (data_read == 0x8000 && rom_buffer[0] == 0xe9 && rom_buffer[1] == 0x8f &&
                rom_buffer[2] == 0x7e && strncmp((char*)(&rom_buffer[0x4cd4]), "IBM", 3) == 0) {

                rom_base = PhysMake(0xf600, 0); // BASIC
            }

            if (rom_base) {
                /* write buffer into ROM */
                for (Bitu i=0; i<data_read; i++) phys_writeb((PhysPt)(rom_base + i), rom_buffer[i]);
                MEM_CodeWritten(rom_base,data_read);

                if (rom_base == 0xc0000) {
                    /* initialize video BIOS */
                    phys_writeb(PhysMake(0xf000, 0xf065), 0xcf);
                    MEM_CodeWritten(PhysMake(0xf000, 0xf065), 1);
                    reg_flags &= ~FLAG_IF;
                    CALLBACK_RunRealFar(0xc000, 0x0003);
                    LOG_MSG("Video BIOS ROM loaded and initialized.");
                }
                else WriteOut(MSG_Get("PROGRAM_LOADROM_BASIC_LOADED"));
            }
            else WriteOut(MSG_Get("PROGRAM_LOADROM_UNRECOGNIZED"));
        }
        catch(...) {
            return;
        }
    }
};

static void LOADROM_ProgramStart(Program * * make) {
    *make=new LOADROM;
}

#if C_DEBUG
# if !defined(OSFREE)
class BIOSTEST : public Program {
public:
    void Run(void) override {
        if (!(cmd->FindCommand(1, temp_line))) {
            WriteOut(MSG_Get("PROGRAM_BIOSTEST_SPECIFY_FILE"));
            return;
        }
        if (cmd->FindExist("-?", false) || cmd->FindExist("/?", false)) {
            WriteOut(MSG_Get("PROGRAM_BIOSTEST_HELP"));
            return;
        }

        uint8_t drive;
        char fullname[DOS_PATHLENGTH];
        localDrive* ldp = nullptr;
        if (!DOS_MakeName(DOS_QuotedWord(temp_line).c_str(), fullname, &drive)) {
            WriteOut(MSG_Get("PROGRAM_BIOSTEST_OPEN_ERROR"));
            return;
        }

        try {
            /* try to read ROM file into buffer */
            ldp = dynamic_cast<localDrive*>(Drives[drive]);
            if (!ldp) return;

            FILE* tmpfile = ldp->GetSystemFilePtr(fullname, "rb");
            if (tmpfile == NULL) {
                WriteOut(MSG_Get("PROGRAM_BIOSTEST_OPEN_ERROR"));
                return;
            }
            fseek(tmpfile, 0L, SEEK_END);
            if (ftell(tmpfile) > 64 * 1024) {
                WriteOut(MSG_Get("PROGRAM_BIOSTEST_TOO_LARGE"));
                fclose(tmpfile);
                return;
            }
            fseek(tmpfile, 0L, SEEK_SET);
            uint8_t buffer[64 * 1024];
            Bitu data_read = fread(buffer, 1, sizeof(buffer), tmpfile);
            fclose(tmpfile);

            uint32_t rom_base = PhysMake(0xf000, 0); // override regular dosbox bios
                    /* write buffer into ROM */
            for (Bitu i = 0; i < data_read; i++) phys_writeb((PhysPt)(rom_base + i), buffer[i]);
            MEM_CodeWritten(rom_base,data_read);

            //Start executing this bios
            memset(&cpu_regs, 0, sizeof(cpu_regs));
            memset(&Segs, 0, sizeof(Segs));
            CPU_SegUpdateFastAll();

            SegSet16(cs, 0xf000);
            reg_eip = 0xfff0;
        }
        catch (...) {
            return;
        }
    }
};

static void BIOSTEST_ProgramStart(Program** make) {
    *make = new BIOSTEST;
}
# endif
#endif

/* non-bootable MS-DOS floppy disk boot sector.
 * will be modified as appropriate. */
unsigned char this_is_not_a_bootable_partition[512] = {
  0xeb, 0x3c, 0x90, 0x6d, 0x6b, 0x64, 0x6f, 0x73, 0x66, 0x73, 0x00, 0x00, 0x02, 0x01, 0x01, 0x00,
  0x02, 0xe0, 0x00, 0x40, 0x0b, 0xf0, 0x09, 0x00, 0x12, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x29, 0xce, 0xf2, 0x4e, 0xda, 0x20, 0x20, 0x20, 0x20, 0x20,
  0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x46, 0x41, 0x54, 0x31, 0x32, 0x20, 0x20, 0x20, 0x0e, 0x1f,
  0xbe, 0x5b, 0x7c, 0xac, 0x22, 0xc0, 0x74, 0x0b, 0x56, 0xb4, 0x0e, 0xbb, 0x07, 0x00, 0xcd, 0x10,
  0x5e, 0xeb, 0xf0, 0x32, 0xe4, 0xcd, 0x16, 0xcd, 0x19, 0xeb, 0xfe, 0x54, 0x68, 0x69, 0x73, 0x20,
  0x69, 0x73, 0x20, 0x6e, 0x6f, 0x74, 0x20, 0x61, 0x20, 0x62, 0x6f, 0x6f, 0x74, 0x61, 0x62, 0x6c,
  0x65, 0x20, 0x64, 0x69, 0x73, 0x6b, 0x2e, 0x20, 0x20, 0x50, 0x6c, 0x65, 0x61, 0x73, 0x65, 0x20,
  0x69, 0x6e, 0x73, 0x65, 0x72, 0x74, 0x20, 0x61, 0x20, 0x62, 0x6f, 0x6f, 0x74, 0x61, 0x62, 0x6c,
  0x65, 0x20, 0x66, 0x6c, 0x6f, 0x70, 0x70, 0x79, 0x20, 0x61, 0x6e, 0x64, 0x0d, 0x0a, 0x70, 0x72,
  0x65, 0x73, 0x73, 0x20, 0x61, 0x6e, 0x79, 0x20, 0x6b, 0x65, 0x79, 0x20, 0x74, 0x6f, 0x20, 0x74,
  0x72, 0x79, 0x20, 0x61, 0x67, 0x61, 0x69, 0x6e, 0x20, 0x2e, 0x2e, 0x2e, 0x20, 0x0d, 0x0a, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x55, 0xaa
};

const uint8_t freedos_mbr[] = {
    0xFA,0xFC,0x31,0xC0,0x8E,0xD0,0x8E,0xD8,0xBD,0x00,0x7C,0x8D,0x66,0xE0,0xFB,0xB8,
    0xE0,0x1F,0x8E,0xC0,0x89,0xEE,0x89,0xEF,0xB9,0x00,0x01,0xF3,0xA5,0xEA,0x22,0x7C, // 10h
    0xE0,0x1F,0x8E,0xD8,0x8E,0xD0,0x31,0xC0,0x8E,0xC0,0x8D,0xBE,0xBE,0x01,0xF6,0x05, // 20h
    0x80,0x75,0x6D,0x83,0xC7,0x10,0x81,0xFF,0xFE,0x7D,0x72,0xF2,0xE8,0xC4,0x00,0x6E,
    0x6F,0x20,0x61,0x63,0x74,0x69,0x76,0x65,0x20,0x70,0x61,0x72,0x74,0x69,0x74,0x69, // 40h
    0x6F,0x6E,0x20,0x66,0x6F,0x75,0x6E,0x64,0x00,0xEB,0xFE,0xE8,0xA5,0x00,0x72,0x65,
    0x61,0x64,0x20,0x65,0x72,0x72,0x6F,0x72,0x20,0x77,0x68,0x69,0x6C,0x65,0x20,0x72,
    0x65,0x61,0x64,0x69,0x6E,0x67,0x20,0x64,0x72,0x69,0x76,0x65,0x00,0xEB,0xDA,0xE8,
    0x81,0x00,0x70,0x61,0x72,0x74,0x69,0x74,0x69,0x6F,0x6E,0x20,0x73,0x69,0x67,0x6E, // 80h
    0x61,0x74,0x75,0x72,0x65,0x20,0x21,0x3D,0x20,0x35,0x35,0x41,0x41,0x00,0xEB,0xB9,
    0xE8,0x10,0x00,0x72,0xB6,0x26,0x81,0x3E,0xFE,0x7D,0x55,0xAA,0x75,0xD1,0xEA,0x00,
    0x7C,0x00,0x00,0xBB,0xAA,0x55,0xB4,0x41,0xCD,0x13,0x72,0x32,0x81,0xFB,0x55,0xAA,
    0x75,0x2C,0xF6,0xC1,0x01,0x74,0x27,0xEB,0x10,0x10,0x00,0x04,0x00,0x00,0x7C,0x00,
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x8B,0x45,0x08,0xA3,0xD1,0x7C,0x8B,
    0x45,0x0A,0xA3,0xD3,0x7C,0xB8,0x00,0x42,0xBE,0xC9,0x7C,0xCD,0x13,0xC3,0xB8,0x04,
    0x02,0xBB,0x00,0x7C,0x8B,0x4D,0x02,0x8A,0x75,0x01,0xCD,0x13,0xC3,0x31,0xDB,0xB4,
    0x0E,0xCD,0x10,0x5E,0xAC,0x56,0x3C,0x00,0x75,0xF3,0xC3,0x00,0x00,0x00,0x00,0x00, //100h
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00, //110h
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00, //120h
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00, //140h
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00, //180h
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x73,0x73,0x65,0xE3,0x3F,0xBF,0x00,0x00, //1B0h
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x55,0xAA
};
#ifdef WIN32
#include <winioctl.h>
#endif

static void lba2chs3(unsigned char *b3,uint32_t lba,const unsigned int gc,const unsigned int gh,const unsigned int gs) {
	const unsigned int s = (unsigned int)(lba % (uint32_t)gs) + 1u; lba /= (uint32_t)gs;
	const unsigned int h = (unsigned int)(lba % (uint32_t)gh);      lba /= (uint32_t)gh;
	const unsigned int c = (unsigned int) lba;

	(void)gc;

	b3[0] = h;
	b3[1] = s | ((c >> 8u) << 6u);		/* [7:6] cylinder bits 8-9 [5:0] sector */
	b3[2] = c;
}

#if !defined(OSFREE)
class IMGMAKE : public Program {
public:
#ifdef WIN32
    bool OpenDisk(HANDLE* f, OVERLAPPED* o, uint8_t* name) const {
        o->hEvent = INVALID_HANDLE_VALUE;
        *f = CreateFile( (LPCSTR)name, GENERIC_READ | GENERIC_WRITE,
            0,    // exclusive access
            NULL, // default security attributes
            OPEN_EXISTING,
            FILE_FLAG_OVERLAPPED,
            NULL );

        if (*f == INVALID_HANDLE_VALUE) return false;

        // init OVERLAPPED
        o->Internal = 0;
        o->InternalHigh = 0;
        o->Offset = 0;
        o->OffsetHigh = 0;
        o->hEvent = CreateEvent(
            NULL,   // default security attributes
            TRUE,   // manual-reset event
            FALSE,  // not signaled
            NULL    // no name
            );
        return true;
    }

    void CloseDisk(HANDLE f, OVERLAPPED* o) const {
        if(f != INVALID_HANDLE_VALUE) CloseHandle(f);
        if(o->hEvent != INVALID_HANDLE_VALUE) CloseHandle(o->hEvent);
    }

    bool StartReadDisk(HANDLE f, OVERLAPPED* o, uint8_t* buffer, Bitu offset, Bitu size) const {
        o->Offset = (DWORD)offset;
        if (!ReadFile(f, buffer, (DWORD)size, NULL, o) &&
            (GetLastError()==ERROR_IO_PENDING)) return true;
        return false;
    }

    // 0=still waiting, 1=catastrophic failure, 2=success, 3=sector not found, 4=crc error
    Bitu CheckDiskReadComplete(HANDLE f, OVERLAPPED* o) const {
        DWORD numret;
        BOOL b = GetOverlappedResult( f, o, &numret,false);
        if(b) return 2;
        else {
            int error = GetLastError();
            if(error==ERROR_IO_INCOMPLETE)          return 0;
            if(error==ERROR_FLOPPY_UNKNOWN_ERROR)   return 5;
            if(error==ERROR_CRC)                    return 4;
            if(error==ERROR_SECTOR_NOT_FOUND)       return 3;
            return 1;
        }
    }

    Bitu ReadDisk(FILE* f, uint8_t driveletter, Bitu retries_max) {
        unsigned char data[36*2*512];
        HANDLE hFloppy;
        DWORD numret;
        OVERLAPPED o;
        DISK_GEOMETRY geom;

        uint8_t drivestring[] = "\\\\.\\x:"; drivestring[4]=driveletter;
        if(!OpenDisk(&hFloppy, &o, drivestring)) return false;

        // get drive geom
        DeviceIoControl( hFloppy, IOCTL_DISK_GET_DRIVE_GEOMETRY,NULL,0,
        &geom,sizeof(DISK_GEOMETRY),&numret,NULL);

        switch(geom.MediaType) {
            case F5_1Pt2_512: case F3_1Pt44_512: case F3_2Pt88_512: case F3_720_512:
            case F5_360_512: case F5_320_512: case F5_180_512: case F5_160_512:
                break;
            default:
                CloseDisk(hFloppy,&o);
                return false;
        }
        Bitu total_sect_per_cyl = geom.SectorsPerTrack * geom.TracksPerCylinder;
        Bitu cyln_size = 512 * total_sect_per_cyl;

        WriteOut(MSG_Get("PROGRAM_IMGMAKE_FLREAD"),
            geom.Cylinders.LowPart,geom.TracksPerCylinder,
            geom.SectorsPerTrack,(cyln_size*geom.Cylinders.LowPart)/1024);
        WriteOut(MSG_Get("PROGRAM_IMGMAKE_FLREAD2"), "\xdb", "\xb1");

        for(Bitu i = 0; i < geom.Cylinders.LowPart; i++) {
            Bitu result;
            // for each cylinder
            WriteOut("%2u",i);

            if(!StartReadDisk(hFloppy, &o, &data[0], cyln_size*i, cyln_size)){
                CloseDisk(hFloppy,&o);
                return false;
            }
            do {
                result = CheckDiskReadComplete(hFloppy, &o);
                CALLBACK_Idle();
            }
            while (result==0);

            switch(result) {
            case 1:
                CloseDisk(hFloppy,&o);
                return false;
            case 2: // success
                for(Bitu m=0; m < cyln_size/512; m++) WriteOut("\xdb");
                break;
            case 3:
            case 4: // data errors
            case 5:
                for(Bitu k=0; k < total_sect_per_cyl; k++) {
                    Bitu retries=retries_max;
restart_int:
                    StartReadDisk(hFloppy, &o, &data[512*k], cyln_size*i + 512*k, 512);
                    do {
                        result = CheckDiskReadComplete(hFloppy, &o);
                        CALLBACK_Idle();
                    }
                    while (result==0);

                    switch(result) {
                    case 1: // bad error
                        CloseDisk(hFloppy,&o);
                        return false;
                    case 2: // success
                        if(retries==retries_max) WriteOut("\xdb");
                        else WriteOut("\b\b\b\xb1");
                        break;
                    case 3:
                    case 4: // read errors
                    case 5:
                        if(retries!=retries_max) WriteOut("\b\b\b");
                        retries--;
                        switch(result) {
                            case 3: WriteOut("x");
                            case 4: WriteOut("!");
                            case 5: WriteOut("?");
                        }
                        WriteOut("%2d",retries);

                        if(retries) goto restart_int;
                        const uint8_t badfood[]="IMGMAKE BAD FLOPPY SECTOR \xBA\xAD\xF0\x0D";
                        for(uint8_t z = 0; z < 512/32; z++)
                            memcpy(&data[512*k+z*32],badfood,31);
                        WriteOut("\b\b");
                        break;
                    }
                }
                break;
            }
            fwrite(data, 512, total_sect_per_cyl, f);
            WriteOut("%2x%2x\n", data[0], data[1]);
        }
        // seek to 0
        StartReadDisk(hFloppy, &o, &data[0], 0, 512);
        CloseDisk(hFloppy,&o);
        return true;
    }
#endif

    void Run(void) override {
        std::string disktype;
        std::string label;
        std::string src;
        std::string filename;
        std::string dpath;
        std::string tmp;

        int lbamode = -1;
        uint32_t c, h, s;
        uint64_t size = 0, sectors;
        uint16_t alignment = 0; // if nonzero, try to align structures to this multiple of K (i.e. 4K sector alignment)

        if(control->SecureMode()) {
            WriteOut(MSG_Get("PROGRAM_CONFIG_SECURE_DISALLOW"));
            return;
        }
        if(cmd->FindExist("-?")) {
            printHelp();
            return;
        }
        if (cmd->FindExist("/examples")||cmd->FindExist("-examples")) {
            resetcolor = true;
            WriteOut(MSG_Get("PROGRAM_IMGMAKE_EXAMPLE"));
            return;
        }

/*
        this stuff is too frustrating

        // when only a filename is passed try to create the file on the current DOS path
        // if directory+filename are passed first see if directory is a host path, if not
        // maybe it is a DOSBox path.

        // split filename and path
        std::string path = "";
        Bitu spos = temp_line.rfind('\\');
        if(spos==std::string::npos) {
            temp_line.rfind('/');
        }

        if(spos==std::string::npos) {
            // no path separator
            filename=temp_line;
        } else {
            path=temp_line.substr(0,spos);
            filename=temp_line.substr(spos+1,std::string::npos);
        }
        if(filename=="")

        char tbuffer[DOS_PATHLENGTH]= { 0 };
        if(path=="") {
            if(!DOS_GetCurrentDir(DOS_GetDefaultDrive()+1,tbuffer)){
                printHelp();
                return;
            }
            dpath=(std::string)tbuffer;
        }
        WriteOut("path %s, filename %s, dpath %s",
            path.c_str(),filename.c_str(),dpath.c_str());
        return;
*/

        bool ForceOverwrite = false;
        if (cmd->FindExist("-force",true))
            ForceOverwrite = true;
#ifdef WIN32
        // read from real floppy?
        if(cmd->FindString("-source",src,true)) {
            int retries = 10;
            cmd->FindInt("-retries",retries,true);
            if((retries < 1)||(retries > 99))  {
                printHelp();
                return;
            }
            if((src.length()!=1) || !isalpha(src.c_str()[0])) {
                // only one letter allowed
                printHelp();
                return;
            }

            /* temp_line is the given filename */
            if (!(cmd->FindCommand(1, temp_line)))
                temp_line = "IMGMAKE.IMG";

            bool setdir=false;
            char dirCur[512], dirNew[512];
            if (!dos_kernel_disabled&&getcwd(dirCur, 512)!=NULL&&Drives[DOS_GetDefaultDrive()]&&(!strncmp(Drives[DOS_GetDefaultDrive()]->GetInfo(),"local ",6)||!strncmp(Drives[DOS_GetDefaultDrive()]->GetInfo(),"CDRom ",6))) {
                Overlay_Drive *ddp = dynamic_cast<Overlay_Drive*>(Drives[DOS_GetDefaultDrive()]);
                strcpy(dirNew, ddp!=NULL?ddp->getOverlaydir():Drives[DOS_GetDefaultDrive()]->GetBaseDir());
                strcat(dirNew, Drives[DOS_GetDefaultDrive()]->curdir);
                if (chdir(dirNew)==0) setdir=true;
            }

            FILE* f = fopen(temp_line.c_str(),"r");
            if (f){
                fclose(f);
                if (!ForceOverwrite) {
                    WriteOut(MSG_Get("PROGRAM_IMGMAKE_FILE_EXISTS"),temp_line.c_str());
                    if (setdir) chdir(dirCur);
                    return;
                }
            }
            f = fopen(temp_line.c_str(),"wb+");
            if (!f) {
                WriteOut(MSG_Get("PROGRAM_IMGMAKE_CANNOT_WRITE"),temp_line.c_str());
                if (setdir) chdir(dirCur);
                return;
            }
            if (setdir) chdir(dirCur);
            // maybe delete f if it failed?
            if(!ReadDisk(f, src.c_str()[0],retries))
                WriteOut(MSG_Get("PROGRAM_IMGMAKE_CANT_READ_FLOPPY"));
            fclose(f);
            if (setdir) runRescan("-Q");
            return;
        }
#endif
        // disk type
        if (!(cmd->FindString("-t",disktype,true))) {
            printHelp();
            return;
        }
        std::transform(disktype.begin(), disktype.end(), disktype.begin(), ::tolower);

        // filesystem label
        cmd->FindString("-label",label,true);

        // alignment
        if (cmd->FindString("-align",tmp,true)) {
            const char *s = tmp.c_str();
            alignment = (uint32_t)strtoul(s,(char**)(&s),0);
            /* if 'K' follows, convert K to sectors */
            if (*s == 'K' || *s == 'k') alignment *= (uint32_t)2u;

            if (alignment == (uint32_t)0 || alignment > (uint32_t)2048/*1MB*/) {
                WriteOut(MSG_Get("PROGRAM_IMGMAKE_ALIGNMENT"));
                return;
            }
        }

        uint8_t mediadesc = 0xF8; // media descriptor byte; also used to differ fd and hd
        uint16_t root_ent = 512; // FAT root directory entries: 512 is for harddisks
        uint16_t disksize = 0;   // disk size of floppy images
        uint32_t sect_per_fat = 0; // allowable range: FAT12 1-12, FAT16 16-256, FAT32 512-2,097,152 sectors
        uint16_t sectors_per_cluster = 0; // max limit: 128
        bool is_fd = false;
        if(disktype=="fd_160") {
            c = 40; h = 1; s = 8; mediadesc = 0xFE; root_ent = 64; sect_per_fat = 1; sectors_per_cluster = 1;
            disksize = 160; is_fd = true;
        } else if(disktype=="fd_180") {
            c = 40; h = 1; s = 9; mediadesc = 0xFC; root_ent = 64; sect_per_fat = 2; sectors_per_cluster = 1;
            disksize = 180; is_fd = true;
        } else if(disktype=="fd_200") {
            c = 40; h = 1; s = 10; mediadesc = 0xFC; root_ent = 64; sect_per_fat = 2; sectors_per_cluster = 2;// root_ent?
            disksize = 200; is_fd = true;
        } else if(disktype=="fd_320") {
            c = 40; h = 2; s = 8; mediadesc = 0xFF; root_ent = 112; sect_per_fat = 1; sectors_per_cluster = 2;
            disksize = 320; is_fd = true;
        } else if(disktype=="fd_360") {
            c = 40; h = 2; s = 9; mediadesc = 0xFD; root_ent = 112; sect_per_fat = 2; sectors_per_cluster = 2;
            disksize = 360; is_fd = true;
        } else if(disktype=="fd_400") {
            c = 40; h = 2; s = 10; mediadesc = 0xFD; root_ent = 112; sect_per_fat = 2; sectors_per_cluster = 2;
            disksize = 400; is_fd = true;
        } else if(disktype=="fd_720") {
            c = 80; h = 2; s = 9; mediadesc = 0xF9; root_ent = 112; sect_per_fat = 3; sectors_per_cluster = 2;
            disksize = 720; is_fd = true;
        } else if(disktype=="fd_1200") {
            c = 80; h = 2; s = 15; mediadesc = 0xF9; root_ent = 224; sect_per_fat = 7; sectors_per_cluster = 1;
            disksize = 1200; is_fd = true;
        } else if(disktype=="fd_1440"||disktype=="fd"||disktype=="floppy") {
            c = 80; h = 2; s = 18; mediadesc = 0xF0; root_ent = 224; sect_per_fat = 9; sectors_per_cluster = 1;
            disksize = 1440; is_fd = true;
        } else if(disktype=="fd_2880") {
            c = 80; h = 2; s = 36; mediadesc = 0xF0; root_ent = 240; sect_per_fat = 9; sectors_per_cluster = 2;
            disksize = 2880; is_fd = true;
        } else if(disktype=="hd_250") {
            c = 489; h = 16; s = 63;
        } else if(disktype=="hd_520") {
            c = 1023; h = 16; s = 63;
        } else if(disktype=="hd_1gig") {
            c = 1023; h = 32; s = 63;
        } else if(disktype=="hd_2gig") {
            c = 1023; h = 64; s = 63;
        } else if(disktype=="hd_4gig") { // fseek only supports 2gb
            c = 1023; h = 130; s = 63;
        } else if(disktype=="hd_8gig") { // fseek only supports 2gb
            c = 1023; h = 255; s = 63;
        } else if(disktype=="hd_st251") { // old 40mb drive
            c = 820; h = 6; s = 17;
        } else if(disktype=="hd_st225") { // even older 20mb drive
            c = 615; h = 4; s = 17;
        } else if(disktype=="hd" || disktype=="vhd") {
            // get size from parameter
            std::string isize;
            if (!(cmd->FindString("-size",isize,true))) {
                // maybe -chs?
                if (!(cmd->FindString("-chs",isize,true))){
                        // user forgot -size and -chs
                        printHelp();
                        return;
                    }
                else {
                    // got chs data: -chs 1023,16,63
                    if(sscanf(isize.c_str(),"%u,%u,%u",&c,&h,&s) != 3) {
                        WriteOut(MSG_Get("PROGRAM_IMGMAKE_BADSIZE"));
                        return;
                    }
                    // sanity-check chs values
                    if((h>255)||(c>1023)||(s>63)) {
                        printHelp();
                        return;
                    }
                    size = (uint64_t)c * (uint64_t)h * (uint64_t)s * 512ULL;
                    if((size < 3*1024*1024ull) || (size > 0x1FFFFFFFFull)/*8GB*/) {
                        // user picked geometry resulting in wrong size
                        WriteOut(MSG_Get("PROGRAM_IMGMAKE_BADSIZE"));
                        return;
                    }
                }
            } else {
                // got -size
                std::istringstream stream(isize);
                stream >> size;
                size *= 1024*1024LL; // size in megabytes
                // low limit: 3 megs, high limit: 2 terabytes
                // Int13 limit would be 8 gigs
                if((size < 3*1024*1024ull) || (size > 0x1FFFFFFFFFFull)/*2TB*/) {
                    // wrong size
                    WriteOut(MSG_Get("PROGRAM_IMGMAKE_BADSIZE"));
                    return;
                }
                if(disktype == "vhd" && size > 2040*1024*1024*1024ull) {/*2040GB*/
                    // wrong size
                    WriteOut(MSG_Get("PROGRAM_IMGMAKE_BADSIZE"));
                    return;
                }
                sectors = size / 512;

                if (alignment != 0u) {
                    sectors += (uint64_t)(alignment - 1u);
                    sectors -= sectors % (uint64_t)alignment;
                }

                // Now that we finally have the proper size, figure out good CHS values
                if (size > 0xFFFFFFFFull/*4GB*/) {
                    /* beyond that point it's easier to just map like LBA and be done with it */
                    h=255;
                    s=63;
                    c=sectors/(h*s);
                }
                else {
                    h=2;
                    while(h*1023*63 < sectors) h <<= 1;
                    if(h>255) h=255;
                    s=8;
                    while(h*s*1023 < sectors) s *= 2;
                    if(s>63) s=63;
                    c=sectors/(h*s);
                    if(c>1023) c=1023;
                }
            }
        } else {
            // user passed a wrong -t argument
            printHelp();
            return;
        }

        std::string t2 = "";
        if(cmd->FindExist("-bat",true)) {
            t2 = "-bat";
        }

        size = (uint64_t)c * (uint64_t)h * (uint64_t)s * 512ULL;
        int64_t bootsect_pos = 0; // offset of the boot sector in clusters
        if(cmd->FindExist("-nofs",true)) {
            bootsect_pos = -1;
        }

        if (cmd->FindExist("-chs",true))
           lbamode = 0;
        else if (cmd->FindExist("-lba",true))
           lbamode = 1;
        else
           lbamode = size > (2048ULL << 20ULL); /* automatically choose LBA for 2GB or larger images */

        /* beyond this point clamp c */
        if (c > 1023) c = 1023;

        /* temp_line is the given filename */
        if (!(cmd->FindCommand(1, temp_line)))
            temp_line = "IMGMAKE.IMG";

        bool setdir=false;
        char dirCur[512], dirNew[512];
        if (!dos_kernel_disabled&&getcwd(dirCur, 512)!=NULL&&Drives[DOS_GetDefaultDrive()]&&!strncmp(Drives[DOS_GetDefaultDrive()]->GetInfo(),"local directory", 15)) {
            Overlay_Drive *ddp = dynamic_cast<Overlay_Drive*>(Drives[DOS_GetDefaultDrive()]);
            strcpy(dirNew, ddp!=NULL?ddp->getOverlaydir():Drives[DOS_GetDefaultDrive()]->GetBaseDir());
            strcat(dirNew, Drives[DOS_GetDefaultDrive()]->curdir);
            if (chdir(dirNew)==0) setdir=true;
        }

#if !defined(WIN32) && !defined(OS2)
        if (setdir&&temp_line[0]!='/'&&!(temp_line[0]=='~'&&temp_line[1]=='/'))
            std::replace(temp_line.begin(), temp_line.end(), '\\', '/');
        pref_struct_stat test;
        std::string homedir(temp_line);
        Cross::ResolveHomedir(homedir);
        std::string homepath=homedir;
        if (!pref_stat(dirname((char *)homepath.c_str()), &test) && test.st_mode & S_IFDIR)
            temp_line = homedir;
#endif
        FILE* f;
        imageDiskVHD* vhd;
        f = fopen(temp_line.c_str(), "r");
        if(f) {
            fclose(f);
            if(!ForceOverwrite) {
                if(!dos_kernel_disabled) WriteOut(MSG_Get("PROGRAM_IMGMAKE_FILE_EXISTS"), temp_line.c_str());
                if(setdir) chdir(dirCur);
                return;
            }
        }
        char extension[6] = {}; // care extensions longer than 3 letters such as '.vhdd'
        if(temp_line.find_last_of('.') != std::string::npos) {
            for(unsigned int i = 0; i < sizeof(extension) - 1; i++) {
                if(temp_line.find_last_of('.') + i > temp_line.length() - 1) break;
                extension[i] = temp_line[temp_line.find_last_of('.') + i];
            }
            extension[sizeof(extension) - 1] = '\0'; // Terminate string just in case
        }
        if (!dos_kernel_disabled) WriteOut(MSG_Get("PROGRAM_IMGMAKE_PRINT_CHS"),temp_line.c_str(),c,h,s);
        LOG_MSG(MSG_Get("PROGRAM_IMGMAKE_PRINT_CHS"),temp_line.c_str(),c,h,s);

        // do it again for fixed chs values
        sectors = size / 512;

        // create the image file
        if(disktype == "vhd") {
            uint32_t ret = imageDiskVHD::CreateDynamic(temp_line.c_str(), size);
            switch(ret) {
            case imageDiskVHD::ERROR_OPENING:
                WriteOut(MSG_Get("PROGRAM_VHDMAKE_ERROPEN"), temp_line.c_str());
                return;
            case imageDiskVHD::ERROR_WRITING:
                WriteOut(MSG_Get("PROGRAM_VHDMAKE_WRITERR"), temp_line.c_str());
                return;
            }
            if(imageDiskVHD::Open(temp_line.c_str(), false, (imageDisk**)&vhd) != imageDiskVHD::OPEN_SUCCESS) {
                WriteOut(MSG_Get("PROGRAM_VHDMAKE_ERROPEN"), temp_line.c_str());
                return;
            }
        }
        else {
            f = fopen64(temp_line.c_str(), "wb+");
            if(!f) {
                if(!dos_kernel_disabled) WriteOut(MSG_Get("PROGRAM_IMGMAKE_CANNOT_WRITE"), temp_line.c_str());
                if(setdir) chdir(dirCur);
                return;
            }

#if (defined (_MSC_VER) && (_MSC_VER >= 1400)) || defined(__MINGW32__)
            if(fseeko64(f, (__int64)(size - 1ull), SEEK_SET)) {
#else
            if(fseeko64(f, static_cast<off_t>(size - 1ull), SEEK_SET)) {
#endif
                if(!dos_kernel_disabled) WriteOut(MSG_Get("PROGRAM_IMGMAKE_NOT_ENOUGH_SPACE"), size);
                fclose(f);
                unlink(temp_line.c_str());
                if(setdir) chdir(dirCur);
                return;
            }
            uint8_t bufferbyte = 0;
            if(fwrite(&bufferbyte, 1, 1, f) != 1) {
                if(!dos_kernel_disabled) WriteOut(MSG_Get("PROGRAM_IMGMAKE_NOT_ENOUGH_SPACE"), size);
                fclose(f);
                unlink(temp_line.c_str());
                if(setdir) chdir(dirCur);
                return;
            }
        }
        // Format the image if not unrequested (and image size<2GB)
        if(bootsect_pos > -1) {
            uint32_t reserved_sectors = 1; /* 1 for the boot sector + BPB. FAT32 will require more */
            uint64_t vol_sectors = 0;
            uint8_t fat_copies = 2; /* number of copies of the FAT */
            uint32_t partsector = 0;
            uint32_t fatlimitmin;
            uint32_t fatlimit;
            int8_t FAT = -1;
            bool spc_changed = false;
            bool rootent_changed = false;

            /* Partition sector override */
            if (cmd->FindString("-partofs",tmp,true)) {
                partsector = atoi(tmp.c_str());
                if (partsector == 0) {
                    WriteOut(MSG_Get("PROGRAM_IMGMAKE_PARTOFS"));
                    fclose(f);
                    unlink(temp_line.c_str());
                    if (setdir) chdir(dirCur);
                    return;
                }
            }

            /* FAT filesystem, user choice */
            if (cmd->FindString("-fat",tmp,true)) {
                FAT = atoi(tmp.c_str());
                if (!(FAT == 12 || FAT == 16 || FAT == 32)) {
                    WriteOut(MSG_Get("PROGRAM_IMGMAKE_FAT"));
                    fclose(f);
                    unlink(temp_line.c_str());
                    if (setdir) chdir(dirCur);
                    return;
                }
            }

            /* FAT copies, user choice */
            if (cmd->FindString("-fatcopies",tmp,true)) {
                fat_copies = atoi(tmp.c_str());
                if (fat_copies < 1u || fat_copies > 4u) {
                    WriteOut(MSG_Get("PROGRAM_IMGMAKE_FATCOPIES"));
                    fclose(f);
                    unlink(temp_line.c_str());
                    if (setdir) chdir(dirCur);
                    return;
                }
            }

            /* Sectors per cluster, user choice */
            if (cmd->FindString("-spc",tmp,true)) {
                sectors_per_cluster = atoi(tmp.c_str());
                if (sectors_per_cluster < 1u || sectors_per_cluster > 128u) {
                    WriteOut(MSG_Get("PROGRAM_IMGMAKE_SPC"));
                    fclose(f);
                    unlink(temp_line.c_str());
                    if (setdir) chdir(dirCur);
                    return;
                }
                if ((sectors_per_cluster & (sectors_per_cluster - 1u)) != 0u) {
                    WriteOut(MSG_Get("PROGRAM_IMGMAKE_SPC2"));
                    fclose(f);
                    unlink(temp_line.c_str());
                    if (setdir) chdir(dirCur);
                    return;
                }
                spc_changed = true;
            }

            /* Root directory count, user choice.
             * Does not apply to FAT32, which makes the root directory an allocation chain like any other directory/file. */
            if (cmd->FindString("-rootdir",tmp,true)) {
                root_ent = atoi(tmp.c_str());
                if (root_ent < 1u || root_ent > 4096u) {
                    WriteOut(MSG_Get("PROGRAM_IMGMAKE_ROOTDIR"));
                    fclose(f);
                    unlink(temp_line.c_str());
                    if (setdir) chdir(dirCur);
                    return;
                }
                rootent_changed = true;
            }

            /* decide partition placement */
            if (mediadesc == 0xF8) {
                if (partsector > (uint32_t)0)
                    bootsect_pos = (int64_t)partsector;
                else
                    bootsect_pos = (int64_t)s;
            }
            else {
                bootsect_pos = 0;
            }

            if (alignment != 0u) {
                bootsect_pos += alignment - 1u;
                bootsect_pos -= bootsect_pos % (int64_t)alignment;
            }

            if (sectors <= (uint64_t)bootsect_pos) {
                WriteOut(MSG_Get("PROGRAM_IMGMAKE_BOOTSECT"));
                fclose(f);
                unlink(temp_line.c_str());
                if (setdir) chdir(dirCur);
                return;
            }
            vol_sectors = sectors - (uint64_t)bootsect_pos;

            if (alignment != 0u) {
                if ((vol_sectors % alignment) != 0u) {
                    WriteOut(MSG_Get("PROGRAM_IMGMAKE_VOLUME_ALIGN"));
                    fclose(f);
                    unlink(temp_line.c_str());
                    if (setdir) chdir(dirCur);
                    return;
                }
            }

            /* auto-decide FAT system */
            if (is_fd) FAT = 12;
            else if (FAT < 0) {
                bool dosver_fat32 = (dos.version.major >= 8) || (dos.version.major == 7 && dos.version.minor >= 10);

                if (vol_sectors >= 2*1024*1024*1024ull/512ull && !dosver_fat32) /* 2GB or larger */
                    FAT = 32;
                else if (vol_sectors >= 512*1024*1024ull/512ull && dosver_fat32) /* 512MB or larger */
                    FAT = 32;
                else if (vol_sectors >= 12*1024*1024ull/512ull) /* 12MB or larger */
                    FAT = 16;
                else
                    FAT = 12;
            }

            /* highest cluster number + 1 */
            switch (FAT) {
                case 32:
                    fatlimit = 0x0FFFFFF6u;
                    fatlimitmin = 0xFFF6u;
                    break;
                case 16:
                    fatlimit = 0xFFF6u;
                    fatlimitmin = 0xFF6u;
                    break;
                case 12:
                    fatlimit = 0xFF6u;
                    fatlimitmin = 0u;
                    break;
                default:
                    abort();
            }

            /* FAT32 increases reserved area to at least 7. Microsoft likes to use 32 */
            if (FAT >= 32)
                reserved_sectors = 32;

            if (alignment != 0u) {
                reserved_sectors += alignment - 1u;
                reserved_sectors -= reserved_sectors % alignment;
            }

            uint8_t sbuf[512];
            if(mediadesc == 0xF8) {
                // is a harddisk: write MBR
                memcpy(sbuf,freedos_mbr,512);
                // active partition
                sbuf[0x1be]=0x80;
                // start head - head 0 has the partition table, head 1 first partition
                // start sector with bits 8-9 of start cylinder in bits 6-7
                // start cylinder bits 0-7
                lba2chs3(sbuf+0x1bf,bootsect_pos,c,h,s);
                // OS indicator
                if (FAT < 32 && (bootsect_pos+vol_sectors) < 65536) { /* 32MB or smaller */
                    if (FAT >= 16)
                        sbuf[0x1c2]=0x04; /* FAT16 within the first 32MB */
                    else
                        sbuf[0x1c2]=0x01; /* FAT12 within the first 32MB */
                }
                else if (!lbamode) { /* 4GB or smaller */
                    if (FAT >= 32)
                        sbuf[0x1c2]=0x0B; /* FAT32 C/H/S */
                    else
                        sbuf[0x1c2]=0x06; /* FAT12/FAT16 C/H/S */
                }
                else {
                    if (FAT >= 32)
                        sbuf[0x1c2]=0x0C; /* FAT32 LBA */
                    else
                        sbuf[0x1c2]=0x0E; /* FAT12/FAT16 LBA */
                }
                // end head (0-based)
                // end sector with bits 8-9 of end cylinder (0-based) in bits 6-7
                // end cylinder (0-based) bits 0-7
                lba2chs3(sbuf+0x1c3,bootsect_pos+vol_sectors-1ul,c,h,s);
                // sectors preceding partition1 (one head)
                host_writed(&sbuf[0x1c6],(uint32_t)bootsect_pos);
                // length of partition1, align to chs value
                host_writed(&sbuf[0x1ca],vol_sectors);

                // write partition table
                if(disktype != "vhd") {
                    fseeko64(f, 0, SEEK_SET);
                    fwrite(&sbuf, 512, 1, f);
                }
                else {
                    vhd->Write_AbsoluteSector(0, sbuf);
                }
            }

            // set boot sector values
            memset(sbuf,0,512);
            // TODO boot code jump
            if (FAT >= 32) {
                sbuf[0]=0xEB; sbuf[1]=0x58; sbuf[2]=0x90; // Windows 98 values
            }
            else {
                sbuf[0]=0xEB; sbuf[1]=0x3c; sbuf[2]=0x90;
            }
            // OEM
            if (FAT >= 32) {
                sprintf((char*)&sbuf[0x03],"MSWIN4.1");
            } else {
                sprintf((char*)&sbuf[0x03],"MSDOS5.0");
            }
            // bytes per sector: always 512
            host_writew(&sbuf[BytsPerSec],512);
            // sectors per cluster: 1,2,4,8,16,...
            // NOTES: SCANDISK.EXE will hang if you ask it to check a FAT12 filesystem with 128 sectors/cluster.
            if (sectors_per_cluster == 0) {
                sectors_per_cluster = 1;
                /* one sector per cluster on anything larger than 200KB is a bit wasteful (large FAT tables).
                 * Improve capacity by starting from a larger value.*/
                if (vol_sectors >= 400) {
                    unsigned int tmp_fatlimit;

                    /* Windows 98 likes multiples of 4KB, which is actually reasonable considering
                     * that it keeps FAT32 efficient. Also, Windows 98 SETUP will crash if sectors/cluster
                     * is too small. Ref: [https://github.com/joncampbell123/dosbox-x/issues/1553#issuecomment-651880604]
                     * and [http://www.helpwithwindows.com/windows98/fat32.html] */
                    if (FAT >= 32) {
                        if (vol_sectors >= 67108864/*32GB*/)
                            sectors_per_cluster = 64; /* 32KB (64*512) */
                        else if (vol_sectors >= 33554432/*16GB*/)
                            sectors_per_cluster = 32; /* 16KB (32*512) */
                        else if (vol_sectors >= 16777216/*8GB*/)
                            sectors_per_cluster = 16; /* 8KB (16*512) */
                        else
                            sectors_per_cluster = 8; /* 4KB (8*512) */
                    }
                    else {
                        /* 1 sector per cluster is very inefficient */
                        if (vol_sectors >= 6144000/*3000MB*/)
                            sectors_per_cluster = 8;
                        else if (vol_sectors >= 1048576/*512MB*/)
                            sectors_per_cluster = 4;
                        else if (vol_sectors >= 131072/*64MB*/)
                            sectors_per_cluster = 2;
                    }

                    /* no more than 5% of the disk */
                    switch (FAT) {
                        case 12:    tmp_fatlimit = ((((vol_sectors / 20u) * (512u / fat_copies)) / 3u) * 2u) + 2u; break;
                        case 16:    tmp_fatlimit =  (((vol_sectors / 20u) * (512u / fat_copies)) / 2u)       + 2u; break;
                        case 32:    tmp_fatlimit =  (((vol_sectors / 20u) * (512u / fat_copies)) / 4u)       + 2u; break;
                        default:    abort();
                    }

                    while ((vol_sectors/sectors_per_cluster) >= (tmp_fatlimit - 2u) && sectors_per_cluster < 0x80u) sectors_per_cluster <<= 1;
                }
            }

            /* if alignment is a power of 2, align sectors per cluster to it */
            if (bitop::ispowerof2(alignment)) {
                while (sectors_per_cluster < 0x80u && sectors_per_cluster < alignment) sectors_per_cluster <<= 1;
            }

            /* FAT12/FAT16 size the root directory so that it is aligned, which then aligns the data area following it */
            if (alignment != 0u && FAT < 32) {
                const uint32_t t_alignment = alignment * (512u / 32u); /* 512 bytes/sector, 32 bytes per dirent = number of root dirents per sector */
                root_ent += t_alignment - 1;
                root_ent -= root_ent % t_alignment;
            }

            while (!is_fd && (vol_sectors/sectors_per_cluster) >= (fatlimit - 2u) && sectors_per_cluster < 0x80u) sectors_per_cluster <<= 1;
            sbuf[SecPerClus]=(uint8_t)sectors_per_cluster;
            // reserved sectors
            host_writew(&sbuf[RsvdSecCnt],reserved_sectors);
            // Number of FATs
            sbuf[NumFATs] = fat_copies;
            // Root entries if not FAT32
            if (FAT < 32) host_writew(&sbuf[RootEntCnt],root_ent);
            // sectors (under 32MB) if not FAT32 and less than 65536
            if (FAT < 32 && vol_sectors < 65536ul) host_writew(&sbuf[TotSec16],vol_sectors);
            // sectors (32MB or larger or FAT32)
            if (FAT >= 32 || vol_sectors >= 65536ul) host_writed(&sbuf[TotSec32],vol_sectors);
            else host_writed(&sbuf[TotSec32],0);
            // media descriptor
            sbuf[Media]=mediadesc;
            // needed entries: (sectors per cluster)
            uint64_t clusters = vol_sectors / sectors_per_cluster; // initial estimate

            // sectors per FAT
            if (FAT >= 32)          sect_per_fat = ((clusters*4u)+511u)/512u;
            else if (FAT >= 16)     sect_per_fat = ((clusters*2u)+511u)/512u;
            // Use standard sect_per_fat values for standard floppy images, otherwise it may required to be adjusted
            else if (!is_fd || sect_per_fat == 0 || (is_fd && (rootent_changed || (fat_copies != 2)))) sect_per_fat = ((((clusters+1u)/2u)*3u)+511u)/512u;

            if (alignment != 0u) {
                if (alignment % fat_copies) {
                    sect_per_fat += alignment - 1u;
                    sect_per_fat -= sect_per_fat % alignment;
                }
                else {
                    const uint32_t t_alignment = alignment / fat_copies; /* we could align sect_per_fat based on ALL copies of the FAT table */
                    sect_per_fat += t_alignment - 1u;
                    sect_per_fat -= sect_per_fat % t_alignment;
                }
            }

            if (alignment != 0u) {
                if ((((uint64_t)sect_per_fat * (uint64_t)fat_copies) % (uint64_t)alignment) != 0u) {
                    WriteOut(MSG_Get("PROGRAM_IMGMAKE_FAT_ALIGN"));
                    fclose(f);
                    unlink(temp_line.c_str());
                    if (setdir) chdir(dirCur);
                    return;
                }
            }

            if (FAT < 32 && sect_per_fat > 256u) {
                WriteOut(MSG_Get("PROGRAM_IMGMAKE_SECTPERFAT"));
                fclose(f);
                unlink(temp_line.c_str());
                if (setdir) chdir(dirCur);
                return;
            }

            uint32_t root_ent_sec = 0;
            uint64_t data_area = vol_sectors - reserved_sectors - (sect_per_fat * fat_copies);
            if (FAT < 32) {
                root_ent_sec = ((root_ent * 32u) + 511u) / 512u;
                data_area -= root_ent_sec;
            }
            clusters = data_area / sectors_per_cluster;
            if (FAT < 32) host_writew(&sbuf[FATSz16],(uint16_t)sect_per_fat);

            if (alignment != 0u) {
                if ((root_ent_sec % alignment) != 0u) {
                    WriteOut(MSG_Get("PROGRAM_IMGMAKE_VOLSIZE"));
                    fclose(f);
                    unlink(temp_line.c_str());
                    if (setdir) chdir(dirCur);
                    return;
                }
            }

            /* Too many or to few clusters can foul up FAT12/FAT16/FAT32 detection and cause corruption! */
            if ((clusters+2u) < fatlimitmin) {
                WriteOut(MSG_Get("PROGRAM_IMGMAKE_CLUSTERS"));
                fclose(f);
                unlink(temp_line.c_str());
                if (setdir) chdir(dirCur);
                return;
            }
            if ((clusters+2u) > fatlimit) {
                clusters = fatlimit-2u;
                WriteOut(MSG_Get("PROGRAM_IMGMAKE_CLUSTERCOUNT"));
                /* Well, if the user wants an oversized partition, hack the total sectors fields to make it work */
                uint32_t adj_vol_sectors =
                    (uint32_t)(reserved_sectors + (sect_per_fat * fat_copies) +
                    (((root_ent * 32u) + 511u) / 512u) + (clusters * sectors_per_cluster));

                // sectors (under 32MB) if not FAT32 and less than 65536
                if (adj_vol_sectors < 65536ul) host_writew(&sbuf[TotSec16],(uint16_t)adj_vol_sectors);
                // sectors (32MB or larger or FAT32)
                if (adj_vol_sectors >= 65536ul) host_writed(&sbuf[TotSec32],adj_vol_sectors);
                else host_writed(&sbuf[TotSec32],0);
            }

            const unsigned long long first_cluster =
                (unsigned long long)bootsect_pos + reserved_sectors +
                ((unsigned long long)sect_per_fat * (unsigned long long)fat_copies) +
                (unsigned long long)root_ent_sec;

            /* do not validate alignment of data area, because some of the fd and hd presets might
             * violate it, but certainly make sure that the first cluster is aligned */
            if (alignment != 0u) {
                if ((first_cluster % (unsigned long long)alignment) != 0ull) {
                    WriteOut(MSG_Get("PROGRAM_IMGMAKE_CLUSTER_ALIGN"));
                    fclose(f);
                    unlink(temp_line.c_str());
                    if (setdir) chdir(dirCur);
                    return;
                }
            }

            // sectors per track
            host_writew(&sbuf[SecPerTrk],s);
            // heads
            host_writew(&sbuf[NumHeads],h);
            // hidden sectors
            host_writed(&sbuf[HiddSec],(uint32_t)bootsect_pos);
            /* after 0x24, FAT12/FAT16 and FAT32 diverge in structure */
            if (FAT >= 32) {
                host_writed(&sbuf[FATSz32],sect_per_fat);
                sbuf[0x28] = 0x00; // FAT is mirrored at runtime because that is what DOSBox-X's FAT driver does
                host_writew(&sbuf[0x2A],0x0000); // FAT32 version 0.0
                host_writed(&sbuf[0x2C],2); // root directory starting cluster
                host_writew(&sbuf[0x30],1); // sector number in reserved area of FSINFO structure
                host_writew(&sbuf[0x32],6); // sector number in reserved area of backup boot sector
                // BIOS drive
                sbuf[DrvNum32] = (mediadesc == 0xF8) ? 0x80 : 0x00;
                // ext. boot signature
                sbuf[BootSig32] = 0x29;
                // Volume label
                sprintf((char*)&sbuf[VolLab32], "NO NAME    ");
                // volume serial number
                // let's use the BIOS time (cheap, huh?)
                host_writed(&sbuf[VolID32], mem_readd(BIOS_TIMER));
                // file system type
                sprintf((char*)&sbuf[FilSysType32],"FAT32   ");
            }
            else { /* FAT12/FAT16 */
                // BIOS drive
                sbuf[BootSig] = 0x29;
                // Volume label
                sprintf((char*)&sbuf[VolLab], "NO NAME    ");
                // volume serial number
                // let's use the BIOS time (cheap, huh?)
                host_writed(&sbuf[VolID], mem_readd(BIOS_TIMER));
                if(is_fd) {
                    uint8_t index = 0;
                    while(DiskGeometryList[index].cylcount != 0) {
                        if(DiskGeometryList[index].ksize == disksize) {
                            sbuf[Media] = DiskGeometryList[index].mediaid;
                            mediadesc = DiskGeometryList[index].mediaid;
                            host_writew(&sbuf[SecPerTrk],DiskGeometryList[index].secttrack);
                            host_writew(&sbuf[NumHeads], DiskGeometryList[index].headscyl);
                            host_writew(&sbuf[BytsPerSec], DiskGeometryList[index].bytespersect);
                            sbuf[SecPerClus] = spc_changed ? sectors_per_cluster : DiskGeometryList[index].sectcluster;
                            host_writew(&sbuf[RootEntCnt], rootent_changed ? root_ent : DiskGeometryList[index].rootentries);
                            host_writew(&sbuf[FATSz16],sect_per_fat);
                            break;
                        }
                        index++;
                    }
                }
                // BIOS drive
                sbuf[DrvNum] = (mediadesc == 0xF8) ? 0x80 : 0x00;
                // file system type
                if (FAT >= 16)  sprintf((char*)&sbuf[FilSysType],"FAT16   ");
                else            sprintf((char*)&sbuf[FilSysType],"FAT12   ");
            }
            // boot sector signature
            host_writew(&sbuf[BootSign],0xAA55);

            // if anything should try to boot this partition, add code to print an error message instead of
            // letting the CPU run wild through not executable code.
            if (FAT >= 32) {
                // the code expects to load a string from a fixed address.
                // we're relocating it to make room for FAT32 structures so some patching is required.
                memcpy(sbuf+BootCode32,this_is_not_a_bootable_partition+0x3E,BootSign - BootCode32);
                host_writew(sbuf+0x5D,0x7C77); // 0x7C5D: MOV SI,<stringaddr> we are patching the <stringaddr>
            }
            else {
                memcpy(sbuf+BootCode,this_is_not_a_bootable_partition+0x3E,BootSign - BootCode);
            }

            // write label
            if (!label.empty()) {
                const char *s = label.c_str();
                unsigned int i;
                char *d;

                if (FAT >= 32) d = (char*)sbuf + VolLab32;
                else d = (char*)sbuf + VolLab;

                for (i=0;i < 11 && *s;i++) *d++ = *s++;
                for (   ;i < 11;      i++) *d++ = ' ';
            }

            // write the boot sector
            if(disktype == "vhd") {
                vhd->Write_AbsoluteSector(bootsect_pos, sbuf);
            }
            else {
                fseeko64(f, bootsect_pos * 512, SEEK_SET);
                fwrite(&sbuf, 512, 1, f);
            }
            // FAT32: Write backup copy too.
            //        The BPB we wrote says sector 6 from start of volume
            if(FAT >= 32) {
                if(disktype != "vhd") {
                    fseeko64(f, (bootsect_pos + 6u) * 512, SEEK_SET);
                    fwrite(&sbuf, 512, 1, f);
                }
                else {
                    vhd->Write_AbsoluteSector((bootsect_pos + 6u), sbuf);
                }
            }
            // FAT32: Write FSInfo sector too at sector 1 from start of volume.
            //        Windows 98 behavior shows that the FSInfo is duplicated
            //        along with the boot sector.
            if (FAT >= 32) {
                memset(sbuf,0,512);
                host_writed(&sbuf[0x000],0x41615252); /* "RRaA" */
                host_writed(&sbuf[0x1e4],0x61417272); /* "rrAa" */
                host_writed(&sbuf[0x1e8],(uint32_t)(clusters-1)); /* Last known free cluster count */
                host_writed(&sbuf[0x1ec],3);          /* Next free cluster. We used 2 for the root dir, so 3 is next */
                host_writed(&sbuf[0x1fc],0xAA550000); /* signature */
                if(disktype != "vhd") {
                    fseeko64(f, (bootsect_pos + 1u) * 512, SEEK_SET);
                    fwrite(&sbuf, 512, 1, f);
                    fseeko64(f, (bootsect_pos + 6u + 1u) * 512, SEEK_SET);
                    fwrite(&sbuf, 512, 1, f);
                }
                else {
                    vhd->Write_AbsoluteSector((bootsect_pos + 1u), sbuf);
                    vhd->Write_AbsoluteSector((bootsect_pos + 6u +1u), sbuf);
                }
            }

            // write FATs
            memset(sbuf,0,512);
            if (FAT >= 32) {
                host_writed(&sbuf[0],0x0FFFFF00 | mediadesc);
                host_writed(&sbuf[4],0x0FFFFFFF);

                /* The code above marks cluster 2 as the start of the root directory. */
                host_writed(&sbuf[8],0x0FFFFFFF);
            }
            else if (FAT >= 16)
                host_writed(&sbuf[0],0xFFFFFF00 | mediadesc);
            else
                host_writed(&sbuf[0],0xFFFF00 | mediadesc);

            for (unsigned int fat=0;fat < fat_copies;fat++) {
                if(disktype != "vhd") {
                    fseeko64(f, (off_t)(((unsigned long long)bootsect_pos + reserved_sectors + (unsigned long long)sect_per_fat * (unsigned long long)fat) * 512ull), SEEK_SET);
                    fwrite(&sbuf, 512, 1, f);
                }
                else {
                    vhd->Write_AbsoluteSector((unsigned long long)bootsect_pos + reserved_sectors + (unsigned long long)sect_per_fat * (unsigned long long)fat, sbuf);
                }
            }

            // write label in root directory, as first entry
            if (!label.empty()) {
                const char *s = label.c_str();
                unsigned int i;
                char *d;

                unsigned long long sec;

                /* FAT12/FAT16: This points at the root directory area.
                 * FAT32: This points at the root directory only because this code constructed the root directory allocation chain
                 *        starting at cluster 2, which is the first cluster of the data area. */
                sec = (unsigned long long)bootsect_pos + reserved_sectors +
                      ((unsigned long long)sect_per_fat * (unsigned long long)fat_copies);

                memset(sbuf,0,512);

                d = (char*)sbuf;
                for (i=0;i < 11 && *s;i++) *d++ = *s++;
                for (   ;i < 11;      i++) *d++ = ' ';
                sbuf[11] = 0x08; /* volume label */

                if(disktype != "vhd") {
                    fseeko64(f, (off_t)(sec * 512ull), SEEK_SET);
                    fwrite(&sbuf, 512, 1, f);
                }
                else {
                    vhd->Write_AbsoluteSector(sec, sbuf);
                }
            }

            // warning
            if ((sectors_per_cluster*512ul) >= 65536ul)
                WriteOut(MSG_Get("PROGRAM_IMGMAKE_CLUSTER_SIZE"));
        }
        // write VHD footer if requested
        if((mediadesc == 0xF8) && disktype != "vhd" && !strcasecmp(extension, ".vhd")) {
            imageDiskVHD::VHDFooter footer;
            footer.SetDefaults();
            footer.dataOffset = 0xFFFFFFFFFFFFFFFF;
            footer.originalSize = footer.currentSize = size;
            footer.geometry.cylinders = c;
            footer.geometry.heads = h;
            footer.geometry.sectors = s;
            footer.diskType = imageDiskVHD::VHD_TYPE_FIXED;
            imageDiskVHD::mk_uuid((uint8_t*)footer.uniqueId);
            footer.checksum = footer.CalculateChecksum();
            footer.SwapByteOrder();
            // write footer
            fseeko64(f, 0L, SEEK_END);
            fwrite(&footer,512,1,f);
        }
        if(disktype != "vhd") {
            fclose(f);
        }
        else {
            delete vhd;
        }
        // create the batch file
        if(t2 == "-bat") {
            if(temp_line.length() > 3) {
                t2 = temp_line.substr(0,temp_line.length()-4) + ".bat";
            } else {
                t2 = temp_line + ".bat";
            }
            WriteOut("%s\n",t2.c_str());
            f = fopen(t2.c_str(),"wb+");
            if (!f) {
                WriteOut(MSG_Get("PROGRAM_IMGMAKE_CANNOT_WRITE"),t2.c_str());
                if (setdir) {
                    chdir(dirCur);
                    runRescan("-Q");
                }
                return;
            }

            if (bootsect_pos < 0) /* -nofs */
                fprintf(f,"imgmount 2 %s -size 512,%u,%u,%u\r\n",temp_line.c_str(),s,h,c);
            else
                fprintf(f,"imgmount c %s -size 512,%u,%u,%u\r\n",temp_line.c_str(),s,h,c);

            fclose(f);
        }
        if (setdir) {
            chdir(dirCur);
            runRescan("-Q");
        }
        return;
    }
    void printHelp() { // maybe hint parameter?
        resetcolor = true;
        WriteOut(MSG_Get("PROGRAM_IMGMAKE_SYNTAX"));
    }
};

static void IMGMAKE_ProgramStart(Program * * make) {
    *make=new IMGMAKE;
}
#endif

void runImgmake(const char *str) {
#if !defined(OSFREE)
	IMGMAKE imgmake;
	imgmake.cmd=new CommandLine("IMGMAKE", str);
	imgmake.Run();
#endif
}

void swapInDrive(int drive, unsigned int position=0);
#if !defined(OSFREE)
class IMGSWAP : public Program
{
public:
    void ListImgSwaps(void) {
        char name[DOS_NAMELENGTH_ASCII],lname[LFN_NAMELENGTH+1];
        uint32_t size,hsize;uint16_t date;uint16_t time;uint8_t attr;
        /* Command uses dta so set it to our internal dta */
        RealPt save_dta = dos.dta();
        dos.dta(dos.tables.tempdta);
        DOS_DTA dta(dos.dta());
        WriteOut(MSG_Get("PROGRAM_IMGSWAP_STATUS"));
        WriteOut(MSG_Get("PROGRAM_IMGMOUNT_STATUS_FORMAT"),MSG_Get("DRIVE"),MSG_Get("TYPE"),MSG_Get("LABEL"),MSG_Get("SWAP_SLOT"));
        int cols=IS_PC98_ARCH?80:real_readw(BIOSMEM_SEG,BIOSMEM_NB_COLS);
        if (!cols) cols=80;
        for(int p = 1;p < cols;p++) WriteOut("-");
        WriteOut("\n");
        bool none=true;
        for (int d = 0;d < DOS_DRIVES;d++) {
            if (!Drives[d] || (strncmp(Drives[d]->GetInfo(), "fatDrive ", 9) && strncmp(Drives[d]->GetInfo(), "isoDrive ", 9))||(int)DriveManager::GetDisksSize(d)<2) continue;
            char root[7] = {(char)('A'+d),':','\\','*','.','*',0};
            bool ret = DOS_FindFirst(root,DOS_ATTR_VOLUME);
            if (ret) {
                dta.GetResult(name,lname,size,hsize,date,time,attr);
                DOS_FindNext(); //Mark entry as invalid
            } else name[0] = 0;

            /* Change 8.3 to 11.0 */
            const char* dot = strchr(name, '.');
            if(dot && (dot - name == 8) ) {
                name[8] = name[9];name[9] = name[10];name[10] = name[11];name[11] = 0;
            }

            root[1] = 0; //This way, the format string can be reused.
            WriteOut(MSG_Get("PROGRAM_IMGMOUNT_STATUS_FORMAT"),root, Drives[d]->GetInfo(),name,DriveManager::GetDrivePosition(d));
            none=false;
        }
        if (none) WriteOut(MSG_Get("PROGRAM_IMGMOUNT_STATUS_NONE"));
        dos.dta(save_dta);
    }
	void Run() override
    {
        //Hack To allow long commandlines
        ChangeToLongCmd();

        if(cmd->FindExist("/?", true) || cmd->FindExist("-?", true) || cmd->FindExist("?", true)) {
            resetcolor = true;
            WriteOut(MSG_Get("PROGRAM_IMGSWAP_HELP"));
            return;
        }
        if (!cmd->GetCount()) {
            ListImgSwaps();
            return;
        }
        if (!cmd->FindCommand(1,temp_line) || (temp_line.size() > 2) || ((temp_line.size()>1) && (temp_line[1]!=':')) || (!(temp_line[0] >= 'A' && temp_line[0] <= 'Z') && !(temp_line[0] >= 'a' && temp_line[0] <= 'z'))) {
            WriteOut(MSG_Get("SHELL_ILLEGAL_DRIVE"));
            return;
        }
        int d=temp_line[0] - (temp_line[0] >= 'a' && temp_line[0] <= 'z' ?  'a' : 'A');
        if (!Drives[d] || (strncmp(Drives[d]->GetInfo(), "fatDrive ", 9) && strncmp(Drives[d]->GetInfo(), "isoDrive ", 9)) || (int)DriveManager::GetDisksSize(d)<2) {
            ListImgSwaps();
            return;
        }
        if (cmd->FindCommand(2,temp_line)) {
            int swap=atoi(temp_line.c_str());
            if (swap<1||swap>DriveManager::GetDisksSize(d)) {
                WriteOut(MSG_Get("PROGRAM_IMGSWAP_ERROR"), DriveManager::GetDisksSize(d));
                return;
            }
            swapInDrive(d,swap);
        } else
            swapInDrive(d);
        char name[DOS_NAMELENGTH_ASCII],lname[LFN_NAMELENGTH+1];
        uint32_t size,hsize;uint16_t date;uint16_t time;uint8_t attr;
        /* Command uses dta so set it to our internal dta */
        RealPt save_dta = dos.dta();
        dos.dta(dos.tables.tempdta);
        DOS_DTA dta(dos.dta());
        WriteOut(MSG_Get("PROGRAM_IMGMOUNT_STATUS_FORMAT"),MSG_Get("DRIVE"),MSG_Get("TYPE"),MSG_Get("LABEL"),MSG_Get("SWAP_SLOT"));
        int cols=IS_PC98_ARCH?80:real_readw(BIOSMEM_SEG,BIOSMEM_NB_COLS);
        if (!cols) cols=80;
        for(int p = 1;p < cols;p++) WriteOut("-");
        WriteOut("\n");
        char root[7] = {(char)('A'+d),':','\\','*','.','*',0};
        bool ret = DOS_FindFirst(root,DOS_ATTR_VOLUME);
        if (ret) {
            dta.GetResult(name,lname,size,hsize,date,time,attr);
            DOS_FindNext(); //Mark entry as invalid
        } else name[0] = 0;

        /* Change 8.3 to 11.0 */
        const char* dot = strchr(name, '.');
        if(dot && (dot - name == 8) ) {
            name[8] = name[9];name[9] = name[10];name[10] = name[11];name[11] = 0;
        }

        root[1] = 0; //This way, the format string can be reused.
        WriteOut(MSG_Get("PROGRAM_IMGMOUNT_STATUS_FORMAT"),root, Drives[d]->GetInfo(),name,DriveManager::GetDrivePosition(d));
        dos.dta(save_dta);
    }
};

void IMGSWAP_ProgramStart(Program** make)
{
	*make = new IMGSWAP;
}
#endif

// LOADFIX

#if !defined(OSFREE)
class LOADFIX : public Program {
public:
    void Run(void) override;
};
#endif

bool XMS_Active(void);
Bitu XMS_AllocateMemory(Bitu size, uint16_t& handle);
Bitu XMS_FreeMemory(Bitu handle);
uint8_t EMM_AllocateMemory(uint16_t pages,uint16_t & dhandle,bool can_allocate_zpages);
uint8_t EMM_ReleaseMemory(uint16_t handle);
bool EMS_Active(void);

/* HIMEM.SYS does not store who owns what block, so for -D or -F to work,
 * we need to keep track of handles ourself */
std::vector<uint16_t>       LOADFIX_xms_handles;
std::vector<uint16_t>       LOADFIX_ems_handles;

void LOADFIX_OnDOSShutdown(void) {
    LOADFIX_xms_handles.clear();
    LOADFIX_ems_handles.clear();
}

#if !defined(OSFREE)
void LOADFIX::Run(void)
{
    uint16_t commandNr  = 1;
    Bitu kb             = 64;
    bool xms            = false;
    bool ems            = false;
    bool opta           = false;

    if (cmd->FindExist("-xms",true) || cmd->FindExist("/xms",true)) {
        xms = true;
        kb = 1024;
    }

    if (cmd->FindExist("-ems",true) || cmd->FindExist("/ems",true)) {
        ems = true;
        kb = 1024;
    }

    if (cmd->FindExist("-a",true) || cmd->FindExist("/a",true))
        opta = true;

    if (cmd->GetCount()==1 && (cmd->FindExist("-?", false) || cmd->FindExist("/?", false))) {
        resetcolor = true;
        WriteOut(MSG_Get("PROGRAM_LOADFIX_HELP"));
        return;
    }

    if (cmd->FindCommand(commandNr,temp_line)) {
        if (temp_line[0]=='-' || (temp_line[0]=='/')) {
            char ch = temp_line[1];
            if ((*upcase(&ch)=='D') || (*upcase(&ch)=='F')) {
                // Deallocate all
                if (ems) {
                    for (auto i=LOADFIX_ems_handles.begin();i!=LOADFIX_ems_handles.end();i++) {
                        if (EMM_ReleaseMemory(*i))
                            WriteOut(MSG_Get("PROGRAM_LOADFIX_EMS_FREE"),*i);
                    }
                    LOADFIX_ems_handles.clear();
                    WriteOut(MSG_Get("PROGRAM_LOADFIX_DEALLOCALL"),kb);
                }
                else if (xms) {
                    for (auto i=LOADFIX_xms_handles.begin();i!=LOADFIX_xms_handles.end();i++) {
                        if (XMS_FreeMemory(*i))
                            WriteOut(MSG_Get("PROGRAM_LOADFIX_XMS_FREE"),*i);
                    }
                    LOADFIX_xms_handles.clear();
                    WriteOut(MSG_Get("PROGRAM_LOADFIX_DEALLOCALL"),kb);
                }
                else {
                    DOS_FreeProcessMemory(0x40);
                    WriteOut(MSG_Get("PROGRAM_LOADFIX_DEALLOCALL"),kb);
                }
                return;
            } else {
                // Set mem amount to allocate
                kb = (Bitu)atoi(temp_line.c_str()+1);
                if (kb==0) kb=xms?1024:64;
                commandNr++;
            }
        }
    }

    // Allocate Memory
    if (ems) {
        if (EMS_Active()) {
            uint16_t handle;
            Bitu err;

            /* EMS allocates in 16kb increments */
            kb = (kb + 15u) & (~15u);

            err = EMM_AllocateMemory((uint16_t)(kb/16u)/*16KB pages*/,/*&*/handle,false);
            if (err == 0) {
                WriteOut(MSG_Get("PROGRAM_LOADFIX_EMS_ALLOC"),kb);
                LOADFIX_ems_handles.push_back(handle);
            }
            else {
                WriteOut(MSG_Get("PROGRAM_LOADFIX_EMS_ALLOCERROR"));
            }
        }
        else {
            WriteOut(MSG_Get("PROGRAM_LOADFIX_NOEMS"));
        }
    }
    else if (xms) {
        if (XMS_Active()) {
            uint16_t handle;
            Bitu err;

            err = XMS_AllocateMemory(kb,/*&*/handle);
            if (err == 0) {
                WriteOut(MSG_Get("PROGRAM_LOADFIX_XMS_ALLOC"),kb);
                LOADFIX_xms_handles.push_back(handle);
            }
            else {
                WriteOut(MSG_Get("PROGRAM_LOADFIX_XMS_ALLOCERROR"));
            }
        }
        else {
            WriteOut(MSG_Get("PROGRAM_LOADFIX_NOXMS"));
        }
    }
    else {
        uint16_t segment;
        uint16_t blocks = (uint16_t)(kb*1024/16);
        if (DOS_AllocateMemory(&segment,&blocks)) {
            DOS_MCB mcb((uint16_t)(segment-1));
            if (opta) {
                if (segment < 0x1000) {
                    uint16_t needed = 0x1000 - segment;
                    if (DOS_ResizeMemory(segment,&needed))
                        kb=needed*16/1024;
                }
                else {
                    DOS_FreeMemory(segment);
                    WriteOut(MSG_Get("PROGRAM_LOADFIX_NOALLOC"));
                    return;
                }
            }
            mcb.SetPSPSeg(0x40);            // use fake segment
            WriteOut(MSG_Get("PROGRAM_LOADFIX_ALLOC"),kb);
            // Prepare commandline...
            if (cmd->FindCommand(commandNr++,temp_line)) {
                // get Filename
                char filename[128];
                safe_strncpy(filename,temp_line.c_str(),128);
                // Setup commandline
                char args[256 + 1];
                args[0] = 0;
                bool found = cmd->FindCommand(commandNr++, temp_line);
                while (found) {
                    if (strlen(args) + temp_line.length() + 1 > 256) break;
                    strcat(args, temp_line.c_str());
                    found = cmd->FindCommand(commandNr++, temp_line);
                    if (found) strcat(args, " ");
                }
                // Use shell to start program
                DOS_Shell shell;
                shell.Execute(filename,args);
                DOS_FreeMemory(segment);
                WriteOut(MSG_Get("PROGRAM_LOADFIX_DEALLOC"),kb);
            }
        } else {
            WriteOut(MSG_Get("PROGRAM_LOADFIX_ERROR"),kb);
        }
    }
}

static void LOADFIX_ProgramStart(Program * * make) {
    *make=new LOADFIX;
}
#endif

// RESCAN

#if !defined(OSFREE)
class RESCAN : public Program {
public:
    void Run(void) override;
};

void RESCAN::Run(void)
{
	if (cmd->FindExist("-?", false) || cmd->FindExist("/?", false)) {
		WriteOut(MSG_Get("PROGRAM_RESCAN_HELP"));
		return;
	}
    bool all = false, quiet = false;
    if (cmd->FindExist("-q",true) || cmd->FindExist("/q",true))
        quiet = true;

    uint8_t drive = DOS_GetDefaultDrive();
    if(cmd->FindCommand(1,temp_line)) {
        //-A -All /A /All
        if(temp_line.size() >= 2 && (temp_line[0] == '-' ||temp_line[0] =='/')&& (temp_line[1] == 'a' || temp_line[1] =='A') ) all = true;
        else if(temp_line.size() == 2 && temp_line[1] == ':') {
            lowcase(temp_line);
            drive  = temp_line[0] - 'a';
        }
    }
    // Get current drive
    if (all) {
        for(Bitu i =0; i<DOS_DRIVES;i++) {
            if (Drives[i]) Drives[i]->EmptyCache();
        }
        if (!quiet) WriteOut(MSG_Get("PROGRAM_RESCAN_SUCCESS"));
    } else {
        if (drive < DOS_DRIVES && Drives[drive]) {
            Drives[drive]->EmptyCache();
            if (!quiet) WriteOut(MSG_Get("PROGRAM_RESCAN_SUCCESS"));
        } else
            if (!quiet) WriteOut(MSG_Get("SHELL_EXECUTE_DRIVE_NOT_FOUND"), 'A'+drive);
    }
}

static void RESCAN_ProgramStart(Program * * make) {
    *make=new RESCAN;
}
#endif

void runRescan(const char *str) {
#if !defined(OSFREE)
	RESCAN rescan;
	rescan.cmd=new CommandLine("RESCAN", str);
	rescan.Run();
#endif
}

#if !defined(OSFREE)
/* TODO: This menu code sucks. Write a better one. */
class INTRO : public Program {
public:
    void DisplayMount(void) {
        /* Basic mounting has a version for each operating system.
         * This is done this way so both messages appear in the language file*/
        WriteOut(MSG_Get("PROGRAM_INTRO_MOUNT_START"));
    if (machine == MCH_PC98) {
#if (WIN32)
        WriteOut("\033[44;1m\x86\x52\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44"
            "\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44"
            "\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44"
            "\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44"
            "\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44"
            "\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x56\n"
            "\033[44;1m\x86\x46\033[0m ");
        WriteOut(MSG_Get("PROGRAM_INTRO_MOUNT_EXST_WINDOWS"));
        WriteOut("    \033[44;1m\x86\x46\033[0m\n\033[44;1m\x86\x46\033[0m                                                                             \033[44;1m\x86\x46\033[0m\n\033[44;1m\x86\x46\033[0m ");
        WriteOut(MSG_Get("PROGRAM_INTRO_MOUNT_EXEN_WINDOWS"));
        WriteOut("  \033[37m  \033[44;1m\x86\x46\033[44;1m\n"
            "\033[44;1m\x86\x5A\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44"
            "\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44"
            "\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44"
            "\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44"
            "\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44"
            "\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x5E\033[0m\n"
            );
#else
        WriteOut("\033[44;1m\x86\x52\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44"
            "\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44"
            "\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44"
            "\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44"
            "\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44"
            "\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x56\n"
            "\x86\x46 ");
        WriteOut(MSG_Get("PROGRAM_INTRO_MOUNT_EXST_OTHER"));
        WriteOut("    \x86\x46\n\x86\x46                                                                          \x86\x46\n\x86\x46 ");
        WriteOut(MSG_Get("PROGRAM_INTRO_MOUNT_EXEN_OTHER"));
        WriteOut("  \033[37m  \x86\x46\n"
            "\x86\x5A\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44"
            "\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44"
            "\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44"
            "\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44"
            "\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44"
            "\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x44\x86\x5E\033[0m\n"
            );
#endif
        } else {
#if (WIN32)
            WriteOut("\033[44;1m\xC9\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD"
                "\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD"
                "\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xBB\n"
                "\xBA ");
            WriteOut(MSG_Get("PROGRAM_INTRO_MOUNT_EXST_WINDOWS"));
            WriteOut("\xBA\n\xBA                                                                         \xBA\n\xBA ");
            WriteOut(MSG_Get("PROGRAM_INTRO_MOUNT_EXEN_WINDOWS"));
            WriteOut("\xBA\n"
                "\xC8\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD"
                "\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD"
                "\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xBC\033[0m\n");
#else
            WriteOut("\033[44;1m\xC9\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD"
                "\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD"
                "\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xBB\n"
                "\xBA ");
            WriteOut(MSG_Get("PROGRAM_INTRO_MOUNT_EXST_OTHER"));
            WriteOut("\xBA\n\xBA                                                                      \xBA\n\xBA ");
            WriteOut(MSG_Get("PROGRAM_INTRO_MOUNT_EXEN_OTHER"));
            WriteOut("\xBA\n"
                "\xC8\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD"
                "\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD"
                "\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xBC\033[0m\n");
#endif
        }
        WriteOut(MSG_Get("PROGRAM_INTRO_MOUNT_END"));
    }
    void DisplayUsage(void) {
        uint8_t c;uint16_t n=1;
        WriteOut(MSG_Get("PROGRAM_INTRO_USAGE_TOP"));
        WriteOut(MSG_Get("PROGRAM_INTRO_USAGE_1"));
        DOS_ReadFile (STDIN,&c,&n);
        WriteOut(MSG_Get("PROGRAM_INTRO_USAGE_TOP"));
        WriteOut(MSG_Get("PROGRAM_INTRO_USAGE_2"));
        DOS_ReadFile (STDIN,&c,&n);
        WriteOut(MSG_Get("PROGRAM_INTRO_USAGE_TOP"));
        WriteOut(MSG_Get("PROGRAM_INTRO_USAGE_3"));
        DOS_ReadFile (STDIN,&c,&n);
    }
    void DisplayIntro(void) {
        WriteOut(MSG_Get("PROGRAM_INTRO"));
        WriteOut("\033[44m\033[K\033[0m\n\033[44m\033[K\033[1m\033[1m\t\t\t\t\t\t\t ");
        WriteOut(MSG_Get("PROGRAM_INTRO_MENU_UP"));
        if (machine == MCH_PC98)
            WriteOut("\033[0m\n"
                "\033[44m\033[K\033[1m\033[1m \x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\x86\x43\033[0m\n"
                "\033[44m\033[K\033[0m\n"
                );
        else
            WriteOut(" \033[0m\n"
                "\033[44m\033[K\033[1m\033[1m \xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\xC4\033[0m\n"
                "\033[44m\033[K\033[0m\n"
                );
    }
    void DisplayMenuBefore(void) { WriteOut("\033[44m\033[K\033[33m\033[1m   \033[0m "); }
    void DisplayMenuCursorStart(void) {
        if (machine == MCH_PC98) {
            WriteOut("\033[44m\033[K\033[1m\033[33;44m  \x1C\033[0m\033[5;37;44m ");
        } else {
            WriteOut("\033[44m\033[K\033[1m\033[33;44m  \x10\033[0m\033[5;37;44m ");
        }
    }
    void DisplayMenuCursorEnd(void) { WriteOut("\033[0m\n"); }
    void DisplayMenuNone(void) { WriteOut("\033[44m\033[K\033[0m\n"); }

    bool CON_IN(uint8_t * data) const {
        uint8_t c;
        uint16_t n=1;

        /* handle arrow keys vs normal input,
         * with special conditions for PC-98 and IBM PC */
        if (!DOS_ReadFile(STDIN,&c,&n) || n == 0) return false;

        if (IS_PC98_ARCH) {
            /* translate PC-98 arrow keys to IBM PC escape for the caller */
                 if (c == 0x0B)
                *data = 0x48 | 0x80;    /* IBM extended code up arrow */
            else if (c == 0x0A)
                *data = 0x50 | 0x80;    /* IBM extended code down arrow */
            else
                *data = c;
        }
        else {
            if (c == 0) {
                if (!DOS_ReadFile(STDIN,&c,&n) || n == 0) return false;
                *data = c | 0x80; /* extended code */
            }
            else {
                *data = c;
            }
        }

        return true;
    }

    void Run(void) override {
		if (cmd->FindExist("-?", false) || cmd->FindExist("/?", false)) {
			WriteOut(MSG_Get("PROGRAM_INTRO_HELP"));
			return;
		}
        uint8_t attr = DOS_GetAnsiAttr();
        std::string menuname = "BASIC"; // default
        /* Only run if called from the first shell (Xcom TFTD runs any intro file in the path) */
        if (!cmd->FindExist("-run", true)&&!cmd->FindExist("/run", true)&&DOS_PSP(dos.psp()).GetParent() != DOS_PSP(DOS_PSP(dos.psp()).GetParent()).GetParent()) return;
        if(cmd->FindExist("welcome",false)) {
            void showWelcome(Program *shell);
            showWelcome(this);
            return;
        }
        if(cmd->FindExist("cdrom",false)) {
            WriteOut(MSG_Get("PROGRAM_INTRO_CDROM"));
            if (attr) DOS_SetAnsiAttr(attr);
            return;
        }
        if(cmd->FindExist("mount",false)) {
            WriteOut("\033[2J");//Clear screen before printing
            DisplayMount();
            if (attr) DOS_SetAnsiAttr(attr);
            return;
        }

        if(cmd->FindExist("usage", false)) {
            DisplayUsage();
            if(attr) DOS_SetAnsiAttr(attr);
            return;
        }
        uint8_t c;uint16_t n=1;

#define CURSOR(option) \
    if (menuname==option) DisplayMenuCursorStart(); \
    else DisplayMenuBefore(); \
    WriteOut(MSG_Get("PROGRAM_INTRO_MENU_" option "")); \
    if (menuname==option) DisplayMenuCursorEnd(); \
    else WriteOut("\n");

        /* Intro */

menufirst:
        DisplayIntro();
        CURSOR("BASIC")
        CURSOR("CDROM")
        CURSOR("USAGE")
        DisplayMenuNone(); // None
        CURSOR("INFO")
        CURSOR("QUIT")
        DisplayMenuNone(); // None

        if (menuname=="BASIC") goto basic;
        else if (menuname=="CDROM") goto cdrom;
        else if (menuname=="USAGE") goto usage;
        else if (menuname=="INFO") goto info;
        else if (menuname=="QUIT") goto quit;
        else if (menuname=="GOTO_EXIT") goto goto_exit;

goto_exit:
        WriteOut("\n"); // Give a line
        if (attr) DOS_SetAnsiAttr(attr);
        return;

basic:
        menuname="BASIC";
        WriteOut(MSG_Get("PROGRAM_INTRO_MENU_BASIC_HELP"));
        CON_IN(&c);
        do switch (c) {
            case 0x48|0x80: menuname="QUIT"; goto menufirst; // Up
            case 0x50|0x80: menuname="CDROM"; goto menufirst; // Down
            case 0x1B: menuname="QUIT"; goto menufirst;
            case 0xD:   // Run
                WriteOut("\033[2J");
                WriteOut(MSG_Get("PROGRAM_INTRO"));
                WriteOut("\n");
                DisplayMount();
                DOS_ReadFile (STDIN,&c,&n);
                goto menufirst;
        } while (CON_IN(&c));

cdrom:
        menuname="CDROM";
        WriteOut(MSG_Get("PROGRAM_INTRO_MENU_CDROM_HELP"));
        CON_IN(&c);
        do switch (c) {
            case 0x48|0x80: menuname="BASIC"; goto menufirst; // Up
            case 0x50|0x80: menuname="USAGE"; goto menufirst; // Down
            case 0x1B: menuname="QUIT"; goto menufirst;
            case 0xD:   // Run
                WriteOut(MSG_Get("PROGRAM_INTRO_CDROM"));
                DOS_ReadFile (STDIN,&c,&n);
                goto menufirst;
        } while (CON_IN(&c));

usage:
        menuname="USAGE";
        WriteOut(MSG_Get("PROGRAM_INTRO_MENU_USAGE_HELP"));
        CON_IN(&c);
        do switch (c) {
            case 0x48|0x80: menuname="CDROM"; goto menufirst; // Down
            case 0x50|0x80: menuname="INFO"; goto menufirst; // Down
            case 0x1B: menuname="QUIT"; goto menufirst;
            case 0xD:   // Run
                DisplayUsage();
                goto menufirst;
        } while (CON_IN(&c));

info:
        menuname="INFO";
        WriteOut(MSG_Get("PROGRAM_INTRO_MENU_INFO_HELP"));
        CON_IN(&c);
        do switch (c) {
            case 0x48|0x80: menuname="USAGE"; goto menufirst; // Up
            case 0x50|0x80: menuname="QUIT"; goto menufirst; // Down
            case 0x1B: menuname="QUIT"; goto menufirst;
            case 0xD:   // Run
                WriteOut("\033[2J");
                WriteOut(MSG_Get("PROGRAM_INTRO"));
                WriteOut("\n");
                WriteOut(MSG_Get("PROGRAM_INTRO_INFO"));
                DOS_ReadFile (STDIN,&c,&n);
                goto menufirst;
        } while (CON_IN(&c));

quit:
        menuname="QUIT";
        WriteOut(MSG_Get("PROGRAM_INTRO_MENU_QUIT_HELP"));
        CON_IN(&c);
        do switch (c) {
            case 0x48|0x80: menuname="INFO"; goto menufirst; // Up
            case 0x50|0x80: menuname="BASIC"; goto menufirst; // Down
            case 0xD:   // Run
                menuname="GOTO_EXIT";
                goto menufirst;
        } while (CON_IN(&c));
        if (attr) DOS_SetAnsiAttr(attr);
    }
};

static void INTRO_ProgramStart(Program * * make) {
    *make=new INTRO;
}
#endif

#if !defined(OSFREE)
imageDiskMemory* CreateRamDrive(Bitu sizes[], const int reserved_cylinders, const bool forceFloppy, Program* obj) {
    imageDiskMemory* dsk = NULL;
    //if chs not specified
    if (sizes[1] == 0) {
        uint32_t imgSizeK = (uint32_t)sizes[0];
        //default to 1.44mb floppy
        if (forceFloppy && imgSizeK == 0) imgSizeK = 1440;
        //search for floppy geometry that matches specified size in KB
        int index = 0;
        while (DiskGeometryList[index].cylcount != 0) {
            if (DiskGeometryList[index].ksize == imgSizeK) {
                //create floppy
                dsk = new imageDiskMemory(DiskGeometryList[index]);
                break;
            }
            index++;
        }
        if (dsk == NULL) {
            //create hard drive
            if (forceFloppy) {
                if (obj!=NULL) obj->WriteOut(MSG_Get("PROGRAM_IMGMOUNT_INVALID_FLOPPYSIZE"));
                return NULL;
            }

            // The fatDrive class is hard-coded to assume that disks 2880KB or smaller are floppies,
            //   whether or not they are attached to a floppy controller.  So, let's enforce a minimum
            //   size of 4096kb for hard drives.  Use the other constructor for floppy drives.
            // Note that a size of 0 means to auto-select a size
            if (imgSizeK < 4096) imgSizeK = 4096;

            dsk = new imageDiskMemory(imgSizeK);
        }
    }
    else {
        //search for floppy geometry that matches specified geometry
        int index = 0;
        while (DiskGeometryList[index].cylcount != 0) {
            if (DiskGeometryList[index].cylcount == sizes[3] &&
                DiskGeometryList[index].headscyl == sizes[2] &&
                DiskGeometryList[index].secttrack == sizes[1] &&
                DiskGeometryList[index].bytespersect == sizes[0]) {
                //create floppy
                dsk = new imageDiskMemory(DiskGeometryList[index]);
                break;
            }
            index++;
        }
        if (dsk == NULL) {
            //create hard drive
            if (forceFloppy) {
                if (obj!=NULL) obj->WriteOut(MSG_Get("PROGRAM_IMGMOUNT_INVALID_FLOPPYSIZE"));
                return NULL;
            }
            dsk = new imageDiskMemory((uint16_t)sizes[3], (uint16_t)sizes[2], (uint16_t)sizes[1], (uint16_t)sizes[0]);
        }
    }
    if (!dsk->active) {
        if (obj!=NULL) obj->WriteOut(MSG_Get("PROGRAM_IMGMOUNT_CANT_CREATE"));
        delete dsk;
        return NULL;
    }
    dsk->Set_Reserved_Cylinders((Bitu)reserved_cylinders);
    return dsk;
}
#endif

bool AttachToBiosByIndex(imageDisk* image, const unsigned char bios_drive_index) {
    if (bios_drive_index >= MAX_DISK_IMAGES) return false;
    if (imageDiskList[bios_drive_index] != NULL) {
        /* Notify IDE ATA emulation if a drive is already there */
        if (bios_drive_index >= 2) IDE_Hard_Disk_Detach(bios_drive_index);
        imageDiskList[bios_drive_index]->Release();
    }
    imageDiskList[bios_drive_index] = image;
    imageDiskChange[bios_drive_index] = true;
    image->Addref();

    // let FDC know if we mounted a floppy
    if (bios_drive_index <= 1) {
        FDC_AssignINT13Disk(bios_drive_index);
        incrementFDD();
        updateFloppyDPT();
    }

    return true;
}

bool AttachToBiosAndIdeByIndex(imageDisk* image, const unsigned char bios_drive_index, const unsigned char ide_index, const bool ide_slave) {
    if (!AttachToBiosByIndex(image, bios_drive_index)) return false;
    //if hard drive image, and if ide controller is specified
    if (bios_drive_index >= 2 && bios_drive_index < MAX_DISK_IMAGES) {
        IDE_Hard_Disk_Attach((signed char)ide_index, ide_slave, bios_drive_index);
        updateDPT();
    }
    return true;
}

bool AttachToBiosByLetter(imageDisk* image, const char drive) {
    if (image->hardDrive) {
        //for hard drives, mount hard drives at first available index
        for (int index = 2; index < MAX_DISK_IMAGES; index++) {
            if (imageDiskList[index] == NULL) {
                return AttachToBiosByIndex(image, index);
            }
        }
        LOG_MSG("BIOS: Warning: Four hard drives (Disk no. 2-5) attached to BIOS already. Drive %c not attached", drive);
    }
#if 0
    else if (IS_PC98_ARCH) {
        // FIX_ME: This code is not correct. PC-98 boots from Drive 2 only if Drive 1 is empty.
        //         Currently disable this code since DOSBox-X supports only Drive A (Drive 1) as floppy boot drive anyway.

        //for pc-98 machines, mount floppies at first available index
        for (int index = 0; index < 2; index++) {
            if (imageDiskList[index] == NULL) {
                return AttachToBiosByIndex(image, index);
            }
        }
    }
#endif
    else if ((drive - 'A') < 2) {
        //for PCs, mount floppies only if A: or B: is specified, and then if so, at specified index
        return AttachToBiosByIndex(image, drive - 'A');
    }
    return false;
}

bool AttachToBiosAndIdeByLetter(imageDisk* image, const char drive, const unsigned char ide_index, const bool ide_slave) {
    if (image->hardDrive) {
        //for hard drives, mount hard drives at first available index
        for (int index = 2; index < MAX_DISK_IMAGES; index++) {
            if (imageDiskList[index] == NULL) {
                return AttachToBiosAndIdeByIndex(image, index, ide_index, ide_slave);
            }
        }
        LOG_MSG("BIOS: Warning: Four hard drives (Disk no. 2-5) attached to BIOS already. Drive %c not attached", drive);
    }
#if 0
    else if (IS_PC98_ARCH) {
        // FIX_ME: This code is not correct. PC-98 boots from Drive 2 only if Drive 1 is empty.
        //         Currently disable this code since DOSBox-X supports only Drive A (Drive 1) as floppy boot drive anyway.

        //for pc-98 machines, mount floppies at first available index
        for (int index = 0; index < 2; index++) {
            if (imageDiskList[index] == NULL) {
                return AttachToBiosByIndex(image, index);
            }
        }
    }
#endif
    else if ((drive - 'A') < 2) {
        //for PCs, mount floppies only if A: or B: is specified, and then if so, at specified index
        return AttachToBiosByIndex(image, drive - 'A');
    }
    return false;
}

std::string GetIDEPosition(unsigned char bios_disk_index);
int CDROM_AllocateInterface(const char* physicalPath,int forceCD,uint16_t numDrive,CDROM_Interface **cdrom);
extern int forceCD;

class IMGMOUNT : public Program {
	public:
		bool opt_replace = false;
		std::vector<std::string> options;
		IMGMOUNT(const unsigned int fl=0) : Program(fl) {
		}
		void ListImgMounts(void) {
			char name[DOS_NAMELENGTH_ASCII],lname[LFN_NAMELENGTH+1];
			uint32_t size,hsize;uint16_t date;uint16_t time;uint8_t attr;
			/* Command uses dta so set it to our internal dta */
			RealPt save_dta = dos.dta();
			dos.dta(dos.tables.tempdta);
			DOS_DTA dta(dos.dta());

			WriteOut(MSG_Get("PROGRAM_IMGMOUNT_STATUS_1"));
			WriteOut(MSG_Get("PROGRAM_IMGMOUNT_STATUS_FORMAT"),MSG_Get("DRIVE"),MSG_Get("TYPE"),MSG_Get("LABEL"),MSG_Get("SWAP_SLOT"));
			int cols=IS_PC98_ARCH?80:real_readw(BIOSMEM_SEG,BIOSMEM_NB_COLS);
			if (!cols) cols=80;
			for(int p = 1;p < cols;p++) WriteOut("-");
			WriteOut("\n");
			char swapstr[50];
			bool none=true;
			for (int d = 0;d < DOS_DRIVES;d++) {
				if (!Drives[d] || (strncmp(Drives[d]->GetInfo(), "fatDrive ", 9) && strncmp(Drives[d]->GetInfo(), "isoDrive ", 9))) continue;
				char root[7] = {(char)('A'+d),':','\\','*','.','*',0};
				bool ret = DOS_FindFirst(root,DOS_ATTR_VOLUME);
				if (ret) {
					dta.GetResult(name,lname,size,hsize,date,time,attr);
					DOS_FindNext(); //Mark entry as invalid
				} else name[0] = 0;

				/* Change 8.3 to 11.0 */
				const char* dot = strchr(name, '.');
				if(dot && (dot - name == 8) ) {
					name[8] = name[9];name[9] = name[10];name[10] = name[11];name[11] = 0;
				}

				root[1] = 0; //This way, the format string can be reused.
				WriteOut(MSG_Get("PROGRAM_IMGMOUNT_STATUS_FORMAT"),root, Drives[d]->GetInfo(),name,DriveManager::GetDrivePosition(d));
				none=false;
			}
			if (none) WriteOut(MSG_Get("PROGRAM_IMGMOUNT_STATUS_NONE"));
			WriteOut("\n");
			WriteOut(MSG_Get("PROGRAM_IMGMOUNT_STATUS_2"));
			WriteOut(MSG_Get("PROGRAM_IMGMOUNT_STATUS_NUMBER_FORMAT"),MSG_Get("DRIVE_NUMBER"),MSG_Get("DISK_NAME"),MSG_Get("IDE_POSITION"),MSG_Get("SWAP_SLOT"));
			for(int p = 1;p < cols;p++) WriteOut("-");
			WriteOut("\n");
			none=true;
			for (int index = 0; index < MAX_DISK_IMAGES; index++) {
				if (imageDiskList[index]) {
					int swaps=0;
					if (swapInDisksSpecificDrive == index) {
						for (size_t si=0;si < MAX_SWAPPABLE_DISKS;si++)
							if (diskSwap[si] != NULL)
								swaps++;
					}
					if (!swaps) swaps=1;
					sprintf(swapstr, "%d / %d", swaps==1?1:swapPosition+1, swaps);
					WriteOut(MSG_Get("PROGRAM_IMGMOUNT_STATUS_NUMBER_FORMAT"), std::to_string(index).c_str(), dynamic_cast<imageDiskElToritoFloppy *>(imageDiskList[index])!=NULL?"El Torito floppy drive":imageDiskList[index]->diskname.c_str(), GetIDEPosition(index).c_str(), swapstr);
					none=false;
				}
			}
			if (none) WriteOut(MSG_Get("PROGRAM_IMGMOUNT_STATUS_NONE"));
			dos.dta(save_dta);
		}
		void Run(void) override {
			//Hack To allow long commandlines
			ChangeToLongCmd();
			/* In secure mode don't allow people to change imgmount points.
			 * Neither mount nor unmount */
			if(control->SecureMode()) {
				WriteOut(MSG_Get("PROGRAM_CONFIG_SECURE_DISALLOW"));
				return;
			}
			imageDisk * newImage = NULL;
			char drive = -1;
			std::vector<std::string> paths;
			if (!cmd->GetCount()) {
				ListImgMounts();
				return;
			}
			//show help if /? or -?
			if (cmd->FindExist("/?", true) || cmd->FindExist("-?", true) || cmd->FindExist("?", true) || cmd->FindExist("-help", true)) {
				resetcolor = true;
				WriteOut(MSG_Get("PROGRAM_IMGMOUNT_HELP"));
				return;
			}
			if (cmd->FindExist("/examples")||cmd->FindExist("-examples")) {
				resetcolor = true;
				WriteOut(MSG_Get("PROGRAM_IMGMOUNT_EXAMPLE"));
				return;
			}

			bool roflag = false;
			if (cmd->FindExist("-ro",true))
				roflag = true;

			bool unmount = false;
			if (cmd->FindExist("-u",true))
				unmount = true;

			//initialize more variables
			unsigned long el_torito_floppy_base=~0UL;
			unsigned char el_torito_floppy_type=0xFF;
			bool ide_slave = false;
			signed char ide_index = -1;
			char el_torito_cd_drive = 0;
			std::string el_torito;
			std::string ideattach="auto";
			std::string type="hdd";
			uint8_t tdr = 0;
			std::string bdisk;
			int bdisk_number=-1;
			std::string device_spec;
			std::string device_spec_opts;

			//this code simply sets default type to "floppy" if mounting at A: or B: --- nothing else
			// get first parameter - which is probably the drive letter to mount at (A-Z or A:-Z:) - and check it if is A or B or A: or B:
			// default to floppy for drive letters A and B and numbers 0 and 1
			//2026/06/07: Allow the drive spec to start with ':' and then some device string, such as ":ide:1m" to mount directly
			//            to IDE emulation as primary master, instead of mounting to a drive letter. Separate :ide from :1m so that
			//            parsing is simpler (device type from additional options), now for IDE, and for future SATA and SCSI emulation too.
			if (cmd->FindCommand(1,temp_line,/*remove*/true)) {
				if (temp_line.size() >= 1 && temp_line[0] == ':') {
					/* device spec such as ":ide:1m" */
					const char *s = temp_line.c_str();
					assert(*s == ':'); s++; /* sanity check */
					device_spec.clear();
					while (*s && *s != ':') device_spec += *s++;
					if (*s == ':') {
						s++;
						device_spec_opts = s;
					}

					LOG(LOG_MISC,LOG_DEBUG)("IMGMOUNT to device spec instead of drive letter (experimental): dev='%s' opt='%s'",
						device_spec.c_str(),
						device_spec_opts.c_str());
				}
				else if ((temp_line.size() == 1 || (temp_line.size() == 2 && temp_line[1] == ':')) &&
					(temp_line[0] == '*' || isalpha(temp_line[0]) || isdigit(temp_line[0]))) {
					/* drive letter or number */
					tdr = toupper(temp_line[0]);
					if(tdr=='A'||tdr=='B'||tdr=='0'||tdr=='1') type="floppy";
				}
			}

			if (unmount) {
				if (tdr != 0) {
					Unmount(tdr);
				}
				else if (device_spec == "ide") {
					if (!IDE_CDROM_Detach(device_spec_opts)) {
						LOG_MSG("Unable to detach IDE device");
						WriteOut("Unable to detach IDE device\n");
					}
				}
				else if (device_spec == "scsi") {
					const int id = SCSI_ParseID(device_spec_opts);
					if (id < 0 || !IDE_CDROM_Detach(IDE_SCSI_INDEX(id),IDE_SCSI_SLAVE(id))) {
						LOG_MSG("Unable to detach SCSI device");
						WriteOut("Unable to detach SCSI device\n");
					}
				}
				else if (device_spec == "sata") {
					const int port = SATA_ParsePort(device_spec_opts);
					if (port < 0 || !IDE_CDROM_Detach(IDE_SATA_INDEX(port),false)) {
						LOG_MSG("Unable to detach SATA device");
						WriteOut("Unable to detach SATA device\n");
					}
				}
				else if (device_spec == "usb") {
					const int place = USB_ParsePort(device_spec_opts);
					if (place < 0 || !IDE_CDROM_Detach(IDE_USB_INDEX(place),false)) {
						LOG_MSG("Unable to detach USB device");
						WriteOut("Unable to detach USB device\n");
					}
				}

				if (!cmd->ExistsCommand(2)) return;
			}

			/* if drive letter (not a device spec) was given, it is in "tdr", so don't go calling FindCommand() again for it.
			 * tdr is only assigned if drive letter ('A' to 'Z'), or INT 13h drive number ('0' to '9'), or '*' for the FAT
			 * filesystem mount to auto-assign a drive letter */

			//get the type
			bool rtype=cmd->FindString("-t", type, true);
			std::transform(type.begin(), type.end(), type.begin(), ::tolower);

			if (type == "cdrom") type = "iso"; //Tiny hack for people who like to type -t cdrom
			if (!(type == "floppy" || type == "hdd" || type == "iso" || type == "ram")) {
				WriteOut(MSG_Get("PROGRAM_IMGMOUNT_TYPE_UNSUPPORTED"), type.c_str());
				return;
			}

			//look for -o options
			{
				std::string s;

				while (cmd->FindString("-o", s, true))
					options.push_back(s);
			}

			//look for -replace
			if (cmd->FindExist("-replace",true))
				opt_replace = true;

			//look for -el-torito parameter and remove it from the command line
			cmd->FindString("-el-torito",el_torito,true);
			if(el_torito == "") cmd->FindString("-bootcd", el_torito, true);
			if (el_torito != "") {
				//get el-torito floppy from cdrom mounted at drive letter el_torito_cd_drive
				el_torito_cd_drive = toupper(el_torito[0]);
				//validate the el_torito loading (look for boot image on the cdrom, etc), and
				//  find the el_torito_floppy_base and el_torito_floppy_type values
				if (!PrepElTorito(type, el_torito_cd_drive, el_torito_floppy_base, el_torito_floppy_type)) return;
			}

			//the user can use -bd to mount partitions from an INT 13h BIOS disk mounted image,
			//meaning a disk image attached to INT 13h using IMGMOUNT <number> -fs none. This way,
			//it is possible to mount multiple partitions from one HDD image.
			cmd->FindString("-bd",bdisk,true);
			if (bdisk != "") {
				bdisk_number = atoi(bdisk.c_str());
				if (bdisk_number < 0 || bdisk_number >= MAX_DISK_IMAGES) return;
				if (imageDiskList[bdisk_number] == NULL) {
					WriteOut(MSG_Get("PROGRAM_IMGMOUNT_NOT_ASSIGNED"));
					return;
				}
			}

			//default fstype is fat
			std::string fstype="fat";
			bool rfstype=cmd->FindString("-fs",fstype,true);
			std::transform(fstype.begin(), fstype.end(), fstype.begin(), ::tolower);

			Bitu sizes[4] = { 0,0,0,0 };
			int reserved_cylinders=0;
			std::string reservecyl;

			/* DOSBox-X: to please certain 32-bit drivers like Windows 3.1 WDCTRL, or to emulate older h/w configurations,
			 *           we allow the user or script to specify the number of reserved cylinders. older BIOSes were known
			 *           to subtract 1 or 2 additional cylinders from the total in the fixed disk param table. the -reservecyl
			 *           option allows the number we subtract from the total in INT 13H to be set */
			cmd->FindString("-reservecyl",reservecyl,true);
			if (reservecyl != "") reserved_cylinders = atoi(reservecyl.c_str());

			/* DOSBox-X: we allow "-ide" to allow controlling which IDE controller and slot to attach the hard disk/CD-ROM to */
			cmd->FindString("-ide",ideattach,true);
			std::transform(ideattach.begin(), ideattach.end(), ideattach.begin(), ::tolower);

			if(isdigit(tdr) && tdr - '0' >= 2) { //Allocate to respective slots if drive number is specified
				ide_index = (tdr - '2') / 2;     // Drive number 2 = 1m (index=0, slave=false), 3 = 1s (index=0, slave=true), ...
				ide_slave = (tdr - '2') & 1 ? true : false;
			} else if(ideattach == "auto") {
				//LOG_MSG("IDE: attach=auto type=%s", type);
				if(type != "floppy") {
					if(type == "iso") {
						if(!IDE_controller_occupied(1, false)) { // CD-ROMS default to secondary master if not occupied
							ide_index = 1;
							ide_slave = false;
						}
					}
					if (ide_index < 0) IDE_Auto(ide_index, ide_slave);
				}
			}
			else if (ideattach != "none" && isdigit(ideattach[0]) && ideattach[0] > '0') { /* takes the form [controller]<m/s> such as: 1m for primary master */
				ide_index = ideattach[0] - '1';
				if (ideattach.length() >= 2) ide_slave = (ideattach[1] == 's');
			}

			std::string scsiattach;

			/* DOSBox-X: "-scsi" attaches a CD-ROM or hard disk to the SCSI host adapter ([scsi] section) with this SCSI ID, not to IDE */
			{
				if (cmd->FindString("-scsi",scsiattach,true)) {
					const int id = SCSI_ParseID(scsiattach);
					if (type != "iso" && type != "hdd") {
						WriteOut(MSG_Get("PROGRAM_IMGMOUNT_SCSI_TYPES"));
						return;
					}
					if (!SCSI_AdapterPresent()) {
						WriteOut(MSG_Get("PROGRAM_IMGMOUNT_SCSI_NO_ADAPTER"));
						return;
					}
					if (id < 0) {
						WriteOut(MSG_Get("PROGRAM_IMGMOUNT_SCSI_BAD_ID"));
						return;
					}
					ide_index = IDE_SCSI_INDEX(id);
					ide_slave = IDE_SCSI_SLAVE(id);
					if (!opt_replace && IDE_controller_occupied(ide_index,ide_slave)) {
						WriteOut(MSG_Get("PROGRAM_IMGMOUNT_SCSI_ID_USED"),(unsigned int)id);
						return;
					}
				}
			}

			std::string sataattach;

			/* DOSBox-X: "-sata" attaches a CD-ROM or hard disk to this port of the SATA controller ([sata] section), not to IDE */
			if (cmd->FindString("-sata",sataattach,true)) {
				const int port = SATA_ParsePort(sataattach);
				if (type != "iso" && type != "hdd") {
					WriteOut(MSG_Get("PROGRAM_IMGMOUNT_SATA_TYPES"));
					return;
				}
				if (!scsiattach.empty()) {
					WriteOut(MSG_Get("PROGRAM_IMGMOUNT_SATA_OR_SCSI"));
					return;
				}
				if (SATA_Ports() == 0) {
					WriteOut(MSG_Get("PROGRAM_IMGMOUNT_SATA_NO_CONTROLLER"));
					return;
				}
				if (port < 0) {
					WriteOut(MSG_Get("PROGRAM_IMGMOUNT_SATA_BAD_PORT"),SATA_Ports() - 1u);
					return;
				}
				ide_index = IDE_SATA_INDEX(port);
				ide_slave = false;
				if (!opt_replace && IDE_controller_occupied(ide_index,ide_slave)) {
					WriteOut(MSG_Get("PROGRAM_IMGMOUNT_SATA_PORT_USED"),(unsigned int)port);
					return;
				}
			}

			std::string usbattach;

			/* DOSBox-X: "-usb" attaches a CD-ROM or hard disk to this port of a USB controller ([usb1], [usb2] section) */
			if (cmd->FindString("-usb",usbattach,true)) {
				const int place = USB_ParsePort(usbattach);
				if (type != "iso" && type != "hdd") {
					WriteOut(MSG_Get("PROGRAM_IMGMOUNT_USB_TYPES"));
					return;
				}
				if (!scsiattach.empty() || !sataattach.empty()) {
					WriteOut(MSG_Get("PROGRAM_IMGMOUNT_USB_ONLY"));
					return;
				}
				if (!USB_ControllerPresent()) {
					WriteOut(MSG_Get("PROGRAM_IMGMOUNT_USB_NO_CONTROLLER"));
					return;
				}
				if (place < 0) {
					WriteOut(MSG_Get("PROGRAM_IMGMOUNT_USB_BAD_PORT"));
					return;
				}
				ide_index = IDE_USB_INDEX(place);
				ide_slave = false;
				if (USB_PortTaken(place) || (!opt_replace && IDE_controller_occupied(ide_index,ide_slave))) {
					WriteOut(MSG_Get("PROGRAM_IMGMOUNT_USB_PORT_USED"),usbattach.c_str());
					return;
				}
			}

			//if floppy, don't attach to ide controller
			//if cdrom, file system is iso
			if (type=="floppy") {
				ideattach="none";
			} else if (type=="iso") {
				//str_size=="2048,1,60000,0";   // ignored, see drive_iso.cpp (AllocationInfo)
				fstype = "iso";
			}

			//load the size parameter
			//auto detect hard drives if not specified
			std::string str_size;
			std::string str_chs;
			cmd->FindString("-size", str_size, true);
			cmd->FindString("-chs", str_chs, true);
			if (!ReadSizeParameter(str_size, str_chs, type, sizes)) return;

			if (!rfstype&&(isdigit(tdr) || !device_spec.empty())) fstype="none";

			//for floppies, hard drives, and cdroms, require a drive letter
			//for -fs none, require a number indicating where to mount at
			if(fstype=="fat" || fstype=="iso") {
				if (tdr != 0) {
					/* if fs type if "fat" and we're asked to mount *: then check for that here */
					if (tdr == '*') {
						/* What drives are available? */
						int i_drive = IS_PC98_ARCH ? 'A' : 'C';
						while (i_drive <= 'Z' && Drives[i_drive-'A'] != NULL && (i_drive-'A') < DOS_DRIVES) i_drive++;

						if (i_drive > 'Z') {
							WriteOut_NoParsing("No drive letters available");
							return;
						}

						drive = static_cast<char>(i_drive);
					}
					else {
						int i_drive = toupper(tdr);
						if (!isalpha(i_drive) || (i_drive - 'A') >= DOS_DRIVES || (i_drive - 'A') < 0) {
							WriteOut_NoParsing(MSG_Get("PROGRAM_IMGMOUNT_SPECIFY_DRIVE"));
							return;
						}
						drive = static_cast<char>(i_drive);
					}
				}
			} else if (fstype=="none") {
				if (tdr != 0) {
					drive=tdr;
					if ((drive<'0') || (drive>=MAX_DISK_IMAGES+'0')) {
						WriteOut(MSG_Get("PROGRAM_IMGMOUNT_SPECIFY2"), MAX_DISK_IMAGES-1);
						return;
					}
					int index = drive - '0';
					if (imageDiskList[index]) {
						WriteOut(MSG_Get("PROGRAM_IMGMOUNT_ALREADY_MOUNTED_NUMBER"),index);
						return;
					}
				}
			} else {
				WriteOut(MSG_Get("PROGRAM_IMGMOUNT_FORMAT_UNSUPPORTED"),fstype.c_str());
				return;
			}

			// find all file parameters, assuming that all option parameters have been removed
			bool removed=ParseFiles(temp_line, paths, el_torito != "" || type == "ram" || bdisk != "");

			// some generic checks
			if (el_torito != "") {
				if (paths.size() != 0) {
					WriteOut(MSG_Get("PROGRAM_IMGMOUNT_ELTORITO_NO_FILE"));
					return;
				}
			}
			else if (bdisk != "") {
			}
			else if (type == "ram") {
				if (paths.size() != 0) {
					WriteOut(MSG_Get("PROGRAM_IMGMOUNT_RAMDRIVE_NO_FILE"));
					return;
				}
			}
			else {
				if (paths.size() == 0) {
					if (strcasecmp(temp_line.c_str(), "-u")&&!qmount) WriteOut(MSG_Get("PROGRAM_IMGMOUNT_SPECIFY_FILE"));
					return;
				}
				if (!rtype&&!rfstype&&fstype!="none"&&paths[0].length()>4) {
					const char *ext = strrchr(paths[0].c_str(), '.');
					if (ext != NULL) {
						if (!strcasecmp(ext, ".iso")||!strcasecmp(ext, ".cue")||!strcasecmp(ext, ".bin")||!strcasecmp(ext, ".chd")||!strcasecmp(ext, ".mdf")||!strcasecmp(ext, ".mds")||!strcasecmp(ext, ".gog")||!strcasecmp(ext, ".ins")||!strcasecmp(ext, ".ccd")||!strcasecmp(ext, ".inst")) {
							type="iso";
							fstype="iso";
							if(scsiattach.empty() && sataattach.empty() && usbattach.empty() && (ide_index < 0 || ideattach == "auto")) {
								if(!IDE_controller_occupied(1, false)) { // check if secondary master is already occupied
									ide_index = 1;
									ide_slave = false;
								}
								else IDE_Auto(ide_index, ide_slave);
							}
						} else if (!strcasecmp(ext, ".ima")) {
							type="floppy";
							ideattach="none";
						}
					}
				}
			}

			if (type == "hdd" && drive < 0 && device_spec == "scsi") {
				WriteOut(MSG_Get("PROGRAM_IMGMOUNT_SCSI_HDD_DRIVE"));
				return;
			}
			if (type == "hdd" && drive < 0 && device_spec == "sata") {
				WriteOut(MSG_Get("PROGRAM_IMGMOUNT_SATA_HDD_DRIVE"));
				return;
			}
			if (type == "hdd" && drive < 0 && device_spec == "usb") {
				WriteOut(MSG_Get("PROGRAM_IMGMOUNT_USB_HDD_DRIVE"));
				return;
			}

			int i_drive = drive >= 0 ? drive - 'A' : -1;
			bool exist = i_drive < DOS_DRIVES && i_drive >= 0 && Drives[i_drive];
			//====== call the proper subroutine ======
			if(fstype=="fat") {
#if !defined(OSFREE)
				//mount floppy or hard drive
				if (i_drive < 0) {
					/* not supported */
				}
				else if (bdisk != "") {
					if (!MountPartitionFat(drive, bdisk_number)) return;
				}
				else if (el_torito != "") {
					if (!MountElToritoFat(drive, sizes, el_torito_cd_drive, el_torito_floppy_base, el_torito_floppy_type)) return;
				}
				else if (type == "ram") {
					if (!MountRam(sizes, drive, ide_index, ide_slave, roflag)) return;
				}
				else {
					//supports multiple files
					if (!MountFat(sizes, drive, type == "hdd", str_size, paths, ide_index, ide_slave, reserved_cylinders, roflag)) return;
				}
				if (removed && !exist && i_drive < DOS_DRIVES && i_drive >= 0 && Drives[i_drive]) DOS_SetDefaultDrive(i_drive);
#else
				WriteOut("Mounting FAT filesystem not supported\n");
				return;
#endif
			} else if (fstype=="iso") {
				if (i_drive >= 0) {
					if (bdisk != "") {
						// TODO
						return;
					}
					if (el_torito != "") {
						WriteOut(MSG_Get("PROGRAM_ELTORITO_ISOMOUNT")); /* <- NTS: Will never implement, either */
						return;
					}
					//supports multiple files
					if (!MountIso(drive, paths, ide_index, ide_slave, false)) return;
					if (removed && !exist && i_drive < DOS_DRIVES && i_drive >= 0 && Drives[i_drive]) DOS_SetDefaultDrive(i_drive);
				}
				else {
					if (!MountIsoToDeviceSpec(device_spec, device_spec_opts, paths)) return;
				}
			} else if (fstype=="none") {
				if (drive >= 0) {
					unsigned char driveIndex = drive - '0';

					if (paths.size() > 1) {
						if (driveIndex <= 1) {
							if (swapInDisksSpecificDrive >= 0 && swapInDisksSpecificDrive <= 1 &&
									swapInDisksSpecificDrive != driveIndex) {
								WriteOut(MSG_Get("PROGRAM_IMGMOUNT_MULTIPLE_USED"));
								return;
							}
						}
						else {
							WriteOut(MSG_Get("PROGRAM_IMGMOUNT_MULTIPLE_NOTSUPPORTED"));
							return;
						}
					}

					if (el_torito != "") {
						newImage = new imageDiskElToritoFloppy((unsigned char)el_torito_cd_drive, el_torito_floppy_base, el_torito_floppy_type);
					}
					else if (type == "ram") {
#if !defined(OSFREE)
						newImage = MountImageNoneRam(sizes, reserved_cylinders, driveIndex < 2);
#else
						WriteOut("RAM disk suport not available\n");
						return;
#endif
					}
					else {
						newImage = MountImageNone(paths[0].c_str(), NULL, sizes, reserved_cylinders, roflag);
					}
					if (newImage == NULL) return;
					newImage->Addref();
					if (newImage->hardDrive && (driveIndex < 2)) {
						WriteOut(MSG_Get("PROGRAM_IMGMOUNT_HD_FDPOSITION"));
					}
					else if (!newImage->hardDrive && (driveIndex >= 2)) {
						WriteOut(MSG_Get("PROGRAM_IMGMOUNT_FD_HDPOSITION"));
					}
					else {
						if (AttachToBiosAndIdeByIndex(newImage, (unsigned char)driveIndex, (unsigned char)ide_index, ide_slave)) {
							WriteOut(MSG_Get("PROGRAM_IMGMOUNT_MOUNT_NUMBER"), drive - '0', (!paths.empty()) ? (wpcolon&&paths[0].length()>1&&paths[0].c_str()[0]==':'?paths[0].c_str()+1:paths[0].c_str()) : (el_torito != ""?"El Torito floppy drive":(type == "ram"?"RAM drive":"-")));
							if (!paths.empty()) {
								const char *ext = strrchr(paths[0].c_str(), '.');
								if (ext != NULL) {
									if ((!IS_PC98_ARCH && strcasecmp(ext,".img") && strcasecmp(ext,".ima") && strcasecmp(ext,".vhd") && strcasecmp(ext,".qcow2") && strcasecmp(ext,".td0")) ||
											(IS_PC98_ARCH && strcasecmp(ext,".hdi") && strcasecmp(ext,".nhd") && strcasecmp(ext,".img") && strcasecmp(ext,".ima"))){
										WriteOut(MSG_Get("PROGRAM_MOUNT_UNSUPPORTED_EXT"), ext);
                                        LOG_MSG("IMGMOUNT: Warning: Unsupported extension '%s' for image file '%s'", ext, paths[0].c_str());
									}
								}
							}
							if (swapInDisksSpecificDrive == driveIndex || swapInDisksSpecificDrive == -1) {
								for (size_t si=0;si < MAX_SWAPPABLE_DISKS;si++) {
									if (diskSwap[si] != NULL) {
										diskSwap[si]->Release();
										diskSwap[si] = NULL;
									}
								}
								swapInDisksSpecificDrive = -1;
								if (paths.size() > 1) {
									/* slot 0 is the image we already assigned */
									diskSwap[0] = newImage;
									diskSwap[0]->Addref();
									swapPosition = 0;
									swapInDisksSpecificDrive = driveIndex;

									for (size_t si=1;si < MAX_SWAPPABLE_DISKS && si < paths.size();si++) {
										imageDisk *img = MountImageNone(paths[si].c_str(), NULL, sizes, reserved_cylinders, roflag);

										if (img != NULL) {
											diskSwap[si] = img;
											diskSwap[si]->Addref();
										}
									}
								}
							}
						}
						else {
							WriteOut(MSG_Get("PROGRAM_IMGMOUNT_INVALID_NUMBER"));
						}
					}
					newImage->Release();
					return;
				}
				else if (type == "iso") {
					if (!MountIsoToDeviceSpec(device_spec, device_spec_opts, paths)) return;
				}
				else {
					WriteOut("Unable to attach to %s:%s\n",device_spec.c_str(),device_spec_opts.c_str());
					return;
				}
			}
			else {
				WriteOut(MSG_Get("PROGRAM_IMGMOUNT_INVALID_FSTYPE"));
				return;
			}

			return;
		}

	private:
		bool ReadSizeParameter(const std::string &str_size, const std::string &str_chs, const std::string &type, Bitu sizes[]) {
			bool isCHS = false;
			const char * scan;
			if (str_chs.size() != 0) {
				if (str_size.size() != 0) {
					WriteOut(MSG_Get("PROGRAM_IMGMOUNT_SIZE_CHS"));
					return false;
				}
				isCHS = true;
				scan = str_chs.c_str();
			}
			else if (str_size.size() != 0) {
				scan = str_size.c_str();
			}
			else {
				//nothing specified, so automatic size detection
				return true;
			}
			char number[20];
			Bitu index = 0;
			Bitu count = 0;
			int val;

			//scan through input string
			while (*scan) {
				//separate string by ','
				if (*scan == ',') {
					number[index] = 0; //add null char
					val = atoi(number);
					if (val <= 0) {
						//out of range
						WriteOut(MSG_Get("PROGRAM_IMGMOUNT_INVALID_SIZE"));
						return false;
					}
					sizes[count++] = (unsigned int)val;
					index = 0;
					if (count == 4) {
						//too many commas
						WriteOut(MSG_Get("PROGRAM_IMGMOUNT_INVALID_SIZE"));
						return false;
					}
				}
				else if (index >= 19) {
					//number too large (too many characters, anyway)
					WriteOut(MSG_Get("PROGRAM_IMGMOUNT_INVALID_SIZE"));
					return false;
				}
				else {
					number[index++] = *scan;
				}
				scan++;
			}
			number[index] = 0;
			val = atoi(number);
			if (val <= 0) {
				//out of range
				WriteOut(MSG_Get("PROGRAM_IMGMOUNT_INVALID_SIZE"));
				return false;
			}
			sizes[count++] = (unsigned int)val;
			if (isCHS) {
				if (count == 3) sizes[count++] = 512; //set sector size automatically
				if (count != 4) {
					WriteOut(MSG_Get("PROGRAM_IMGMOUNT_INVALID_SIZE"));
					return false;
				}
				Bitu temp = sizes[3]; //hold on to sector size temporarily
				sizes[3] = sizes[0]; //put cylinders in the right spot
				sizes[0] = temp; //put sector size in the right spot
				temp = sizes[2]; //hold on to sectors temporarily
				sizes[2] = sizes[1]; //put heads in the right spot
				sizes[1] = temp; //put sectors in the right spot
			}
			if (!((type == "ram" && count == 1) || count == 4)) {
				//ram drives require 1 or 4 numbers
				//other drives require 4 numbers
				WriteOut(MSG_Get("PROGRAM_IMGMOUNT_INVALID_SIZE"));
				return false;
			}
			return true;
		}
		bool ParseFiles(std::string &commandLine, std::vector<std::string> &paths, bool nodef) {
			char drive=commandLine[0];
			bool nocont=false;
            if(!isalpha(drive) && !isdigit(drive) && drive != ':'/*device spec such as ":ide:2m"*/) return false;

			while (!nocont) {
				bool usedef=false;
				if (!cmd->FindCommand(1, commandLine)) {
					if (!nodef && !paths.size()) {
						commandLine="IMGMAKE.IMG";
						usedef=true;
                        LOG_MSG("IMGMOUNT: No file specified, using default 'IMGMAKE.IMG'");
					}
					else {
						break;
					}
				}

				if (commandLine[0] == '-'/*unknown option?*/)
					break;

				cmd->EraseCommand(1);

				if (commandLine.empty())
					continue;

				if (commandLine == "empty") {
					/* special name */
					paths.push_back(commandLine);
					continue;
				}
#if defined (WIN32) || defined(OS2)
				// Windows: Workaround for LaunchBox
				if (commandLine.size()>4 && commandLine[0]=='\'' && toupper(commandLine[1])>='A' && toupper(commandLine[1])<='Z' && commandLine[2]==':' && (commandLine[3]=='/' || commandLine[3]=='\\') && commandLine.back()=='\'')
					commandLine = commandLine.substr(1, commandLine.size()-2);
				else if (!paths.size() && commandLine.size()>3 && commandLine[0]=='\'' && toupper(commandLine[1])>='A' && toupper(commandLine[1])<='Z' && commandLine[2]==':' && (commandLine[3]=='/' || commandLine[3]=='\\')) {
					std::string line=cmd->GetRawCmdline();
					trim(line);
					std::size_t space=line.find(' ');
					if (space!=std::string::npos) {
						line=line.substr(space);
						trim(line);
						std::size_t found=line.back()=='\''?line.find_last_of('\''):line.rfind("' ");
						if (found!=std::string::npos&&found>2) {
							commandLine=line.substr(1, found-1);
							nocont=true;
							if (line.size()>3 && !strcasecmp(line.substr(line.size()-3).c_str(), " -u")) Unmount(drive);
						}
					}
				}
#else
				// Linux: Convert backslash to forward slash
				if (commandLine.size() > 0) {
					for (size_t i = 0; i < commandLine.size(); i++) {
						if (commandLine[i] == '\\')
							commandLine[i] = '/';
					}
				}
#endif

				if (!strcasecmp(commandLine.c_str(), "-u")) {
					if (drive == ':') return false; /* device spec: unmounting is handled by the caller */
					bool exist = toupper(drive) - 'A' == DOS_GetDefaultDrive();
					Unmount(drive);
					return exist && drive - 'A' != DOS_GetDefaultDrive();
				}

				char fullname[CROSS_LEN];
				char tmp[CROSS_LEN];
				bool useh = false, readonly = wpcolon&&commandLine.length()>1&&commandLine[0]==':';
				safe_strncpy(tmp, readonly?commandLine.c_str()+1:commandLine.c_str(), CROSS_LEN);
				/* The directory test below reads the structure of the call that answered, and a
				 * call that fails writes neither: `have_stat` says one did, `useh` says which. */
				pref_struct_stat test = {};
				bool have_stat = false;
#if defined(WIN32)
				ht_stat_t htest = {};
				const host_cnv_char_t* host_name = CodePageGuestToHost(tmp);
				const bool host_ok = host_name != NULL && ht_stat(host_name, &htest) == 0;
				const bool plain_ok = pref_stat(tmp, &test) == 0;
				useh = host_ok && !plain_ok;
				have_stat = plain_ok || host_ok;
				if (!have_stat) {
#else
				pref_struct_stat htest = {};
				const bool plain_ok = pref_stat(tmp, &test) == 0;
				have_stat = plain_ok;
				if (!plain_ok) {
#endif
					//See if it works if the ~ are written out
					std::string homedir(commandLine);
					Cross::ResolveHomedir(homedir);
					if (!pref_stat(homedir.c_str(), &test)) {
						commandLine = homedir;
						have_stat = true;
					}
					else {
						// convert dosbox-x filename to system filename
						uint8_t dummy;
						temp_line = tmp;
						int res = get_expanded_files(temp_line, paths, readonly);
						if (res) {
							temp_line = paths[0];
							continue;
						} else if (!DOS_MakeName(DOS_QuotedWord(tmp).c_str(), fullname, &dummy)) {
							/* the drive index is only written when the name is read, and a GUI
							 * mount used to go on with it unwritten */
							if (!qmount) WriteOut(MSG_Get(usedef?"PROGRAM_IMGMOUNT_DEFAULT_NOT_FOUND":"PROGRAM_IMGMOUNT_NON_LOCAL_DRIVE"));
							return false;
						} else if (strncmp(Drives[dummy]->GetInfo(), "local directory", 15) && !qmount) {
							WriteOut(MSG_Get(usedef?"PROGRAM_IMGMOUNT_DEFAULT_NOT_FOUND":"PROGRAM_IMGMOUNT_NON_LOCAL_DRIVE"));
							return false;
						}

						localDrive *ldp = dynamic_cast<localDrive*>(Drives[dummy]);
						if (ldp == NULL) {
							if (!qmount) WriteOut(MSG_Get(usedef?"PROGRAM_IMGMOUNT_DEFAULT_NOT_FOUND":"PROGRAM_IMGMOUNT_FILE_NOT_FOUND"));
							return false;
						}
						ldp->GetSystemFilename(readonly?tmp+1:tmp, fullname);
						if (readonly) tmp[0]=':';
						commandLine = tmp;

						if (pref_stat(readonly?tmp+1:tmp, &test)) {
							temp_line = readonly?tmp+1:tmp;
							int res = get_expanded_files(temp_line, paths, readonly);
							if (res) {
								temp_line = paths[0];
								continue;
							} else if (!qmount)
								WriteOut(MSG_Get(usedef?"PROGRAM_IMGMOUNT_DEFAULT_NOT_FOUND":"PROGRAM_IMGMOUNT_FILE_NOT_FOUND"));
							return false;
						}
					}
				}
				if (have_stat && S_ISDIR(useh?htest.st_mode:test.st_mode)&&!usedef) {
					WriteOut(MSG_Get("PROGRAM_IMGMOUNT_MOUNT"));
					return false;
				}
				paths.push_back(commandLine);
                if(usedef) break;
			}
			return false;
		}

		bool Unmount(char letter) {
			letter = toupper(letter);
			if (isalpha(letter)) { /* if it's a drive letter, then traditional usage applies */
				int i_drive = letter - 'A';
				if (i_drive < DOS_DRIVES && i_drive >= 0 && Drives[i_drive]) {
					//if drive A: or B:
					if (i_drive <= 1)
						FDC_UnassignINT13Disk(i_drive);

					//get reference to image and cdrom before they are possibly destroyed
					const bool partitionMount = Drives[i_drive]->partitionMount;
					const fatDrive* drive = dynamic_cast<fatDrive*>(Drives[i_drive]);
					imageDisk* image = drive ? drive->loadedDisk : NULL;
					const isoDrive* cdrom = dynamic_cast<isoDrive*>(Drives[i_drive]);

					switch (DriveManager::UnmountDrive(i_drive)) {
						case 0: //success
							{
								//detach hard drive or floppy drive from bios and ide controller
								if (image && !partitionMount) DetachFromBios(image);
								/* If the drive letter is also a CD-ROM drive attached to IDE, then let the IDE code know */
								if (cdrom) IDE_CDROM_Detach(i_drive);
								Drives[i_drive] = NULL;
								DOS_EnableDriveMenu(i_drive+'A');
								if (i_drive == DOS_GetDefaultDrive())
									DOS_SetDrive(toupper('Z') - 'A');
								if (!qmount) WriteOut(MSG_Get("PROGRAM_MOUNT_UMOUNT_SUCCESS"), letter);
#if !defined(OSFREE)
								if (cdrom)
									for (int drv=0; drv<2; drv++)
										if (Drives[drv]) {
											fatDrive *fdp = dynamic_cast<fatDrive*>(Drives[drv]);
											if (fdp&&fdp->opts.mounttype==1&&letter==fdp->el.CDROM_drive) {
												char drive='A'+drv;
												Unmount(drive);
											}
										}
#endif
								/* only A: and B: are the BIOS drives with the same index. Hard disk 3 is not drive D: */
								if (i_drive < 2 && imageDiskList[i_drive]) {
									delete imageDiskList[i_drive];
									imageDiskList[i_drive] = NULL;
								}
								if (swapInDisksSpecificDrive == i_drive) {
									for (size_t si=0;si < MAX_SWAPPABLE_DISKS;si++) {
										if (diskSwap[si] != NULL) {
											diskSwap[si]->Release();
											diskSwap[si] = NULL;
										}
									}
									swapInDisksSpecificDrive = -1;
								}
								return true;
							}
						case 1:
							if (!qmount) WriteOut(MSG_Get("PROGRAM_MOUNT_UMOUNT_NO_VIRTUAL"));
							return false;
						case 2:
							if (!qmount) WriteOut(MSG_Get("MSCDEX_ERROR_MULTIPLE_CDROMS"));
							return false;
						default:
							return false;
					}
				}
				else {
					if (!qmount) WriteOut(MSG_Get("PROGRAM_MOUNT_UMOUNT_NOT_MOUNTED"), letter);
					return false;
				}
			}
			else if (isdigit(letter)) { /* DOSBox-X: drives mounted by number (INT 13h) can be unmounted this way */
				int index = letter - '0';

				//detach hard drive or floppy drive from bios and ide controller
				if (index < MAX_DISK_IMAGES && imageDiskList[index]) {
					if (index > 1) IDE_Hard_Disk_Detach(index);
					imageDiskList[index]->Release();
					imageDiskList[index] = NULL;
					imageDiskChange[index] = true;
					if (swapInDisksSpecificDrive == index) {
						for (size_t si=0;si < MAX_SWAPPABLE_DISKS;si++) {
							if (diskSwap[si] != NULL) {
								diskSwap[si]->Release();
								diskSwap[si] = NULL;
							}
						}
						swapInDisksSpecificDrive = -1;
					}
					WriteOut(MSG_Get("PROGRAM_MOUNT_UMOUNT_NUMBER_SUCCESS"), letter);
					return true;
				}
				WriteOut(MSG_Get("PROGRAM_IMGMOUNT_NOT_MOUNTED_NUMBER"), index);
				return false;
			}
			else {
				WriteOut(MSG_Get("PROGRAM_IMGMOUNT_UMOUNT_USAGE"));
				return false;
			}
		}

		bool PrepElTorito(const std::string& type, const char &el_torito_cd_drive, unsigned long &el_torito_floppy_base, unsigned char &el_torito_floppy_type) {
			el_torito_floppy_base = ~0UL;
			el_torito_floppy_type = 0xFF;

			unsigned char entries[2048], *entry, ent_num = 0;
			int header_platform = -1, header_count = 0;
			bool header_final = false;
			int header_more = -1;

			/* must be valid drive letter, C to Z */
			if (!isalpha(el_torito_cd_drive) || el_torito_cd_drive < 'C') {
				WriteOut(MSG_Get("PROGRAM_ELTORITO_LETTER"));
				return false;
			}

			/* drive must not exist (as a hard drive) */
			if (imageDiskList[el_torito_cd_drive - 'A'] != NULL) {
				WriteOut(MSG_Get("PROGRAM_ELTORITO_DRIVE_EXISTS"));
				return false;
			}

			bool GetMSCDEXDrive(unsigned char drive_letter, CDROM_Interface **_cdrom);

			/* get the CD-ROM drive */
			CDROM_Interface *src_drive = NULL;
			if (!GetMSCDEXDrive(el_torito_cd_drive - 'A', &src_drive)) {
				WriteOut(MSG_Get("PROGRAM_ELTORITO_NOT_CDDRIVE"));
				return false;
			}

			/* FIXME: We only support the floppy emulation mode at this time.
			 *        "Superfloppy" or hard disk emulation modes are not yet implemented.
			 *        This mode will never support "no emulation" boot. */
			if (type != "floppy") {
				WriteOut(MSG_Get("PROGRAM_ELTORITO_REQUIRE_FLOPPY"));
				src_drive->Release();
				return false;
			}

			/* Okay. Step #1: Scan the volume descriptors for the Boot Record. */
			unsigned long el_torito_base = 0, boot_record_sector = 0;
			if (!ElTorito_ScanForBootRecord(src_drive, boot_record_sector, el_torito_base)) {
				WriteOut(MSG_Get("PROGRAM_ELTORITO_NO_BOOT_RECORD"));
				src_drive->Release();
				return false;
			}

			LOG_MSG("El Torito emulation: Found ISO 9660 Boot Record in sector %lu, pointing to sector %lu\n",
				boot_record_sector, el_torito_base);

			/* Step #2: Parse the records. Each one is 32 bytes long */
			if (!src_drive->ReadSectorsHost(entries, false, el_torito_base, 1)) {
				WriteOut(MSG_Get("PROGRAM_ELTORITO_ENTRY_UNREADABLE"));
				src_drive->Release();
				return false;
			}

			/* for more information about what this loop is doing, read:
			 * http://download.intel.com/support/motherboards/desktop/sb/specscdrom.pdf
			 */
			/* FIXME: Somebody find me an example of a CD-ROM with bootable code for both x86, PowerPC, and Macintosh.
			 *        I need an example of such a CD since El Torito allows multiple "headers" */
			/* TODO: Is it possible for this record list to span multiple sectors? */
			for (ent_num = 0; ent_num < (2048 / 0x20); ent_num++) {
				entry = entries + (ent_num * 0x20);

				if (memcmp(entry, "\0\0\0\0""\0\0\0\0""\0\0\0\0""\0\0\0\0""\0\0\0\0""\0\0\0\0""\0\0\0\0""\0\0\0\0", 32) == 0)
					break;

				if (entry[0] == 0x01/*header*/) {
					if (!ElTorito_ChecksumRecord(entry)) {
						LOG_MSG("Warning: El Torito checksum error in header(0x01) entry\n");
						continue;
					}

					if (header_count != 0) {
						LOG_MSG("Warning: El Torito has more than one Header/validation entry\n");
						continue;
					}

					if (header_final) {
						LOG_MSG("Warning: El Torito has an additional header past the final header\n");
						continue;
					}

					header_more = -1;
					header_platform = entry[1];
					LOG_MSG("El Torito entry: first header platform=0x%02x\n", header_platform);
					header_count++;
				}
				else if (entry[0] == 0x90/*header, more follows*/ || entry[0] == 0x91/*final header*/) {
					if (header_final) {
						LOG_MSG("Warning: El Torito has an additional header past the final header\n");
						continue;
					}

					header_final = (entry[0] == 0x91);
					header_more = (int)(((unsigned int)entry[2]) + (((unsigned int)entry[3]) << 8u));
					header_platform = entry[1];
					LOG_MSG("El Torito entry: first header platform=0x%02x more=%u final=%u\n", header_platform, header_more, header_final);
					header_count++;
				}
				else {
					if (header_more == 0) {
						LOG_MSG("El Torito entry: Non-header entry count expired, ignoring record 0x%02x\n", entry[0]);
						continue;
					}
					else if (header_more > 0) {
						header_more--;
					}

					if (entry[0] == 0x44) {
						LOG_MSG("El Torito entry: ignoring extension record\n");
					}
					else if (entry[0] == 0x00/*non-bootable*/) {
						LOG_MSG("El Torito entry: ignoring non-bootable record\n");
					}
					else if (entry[0] == 0x88/*bootable*/) {
						if (header_platform == 0x00/*x86*/) {
							unsigned char mediatype = entry[1] & 0xF;
							unsigned short load_segment = ((unsigned int)entry[2]) + (((unsigned int)entry[3]) << 8);
							unsigned char system_type = entry[4];
							unsigned short sector_count = ((unsigned int)entry[6]) + (((unsigned int)entry[7]) << 8);
							unsigned long load_rba = ((unsigned int)entry[8]) + (((unsigned int)entry[9]) << 8) +
								(((unsigned int)entry[10]) << 16) + (((unsigned int)entry[11]) << 24);

							LOG_MSG("El Torito entry: bootable x86 record mediatype=%u load_segment=0x%04x "
									"system_type=0x%02x sector_count=%u load_rba=%lu\n",
									mediatype, load_segment, system_type, sector_count, load_rba);

							/* already chose one, ignore */
							if (el_torito_floppy_base != ~0UL)
								continue;

							if (load_segment != 0 && load_segment != 0x7C0)
								LOG_MSG("El Torito boot warning: load segments other than 0x7C0 not supported yet\n");
							if (sector_count != 1)
								LOG_MSG("El Torito boot warning: sector counts other than 1 are not supported yet\n");

							if (mediatype < 1 || mediatype > 3) {
								LOG_MSG("El Torito boot entry: media types other than floppy emulation not supported yet\n");
								continue;
							}

							el_torito_floppy_base = load_rba;
							el_torito_floppy_type = mediatype;
						}
						else {
							LOG_MSG("El Torito entry: ignoring bootable non-x86 (platform_id=0x%02x) record\n", header_platform);
						}
					}
					else {
						LOG_MSG("El Torito entry: ignoring unknown record ID %02x\n", entry[0]);
					}
				}
			}

			if (el_torito_floppy_type == 0xFF || el_torito_floppy_base == ~0UL) {
				WriteOut(MSG_Get("PROGRAM_ELTORITO_NO_BOOTABLE_FLOPPY"));
				src_drive->Release();
				return false;
			}

			src_drive->Release();
			return true;
		}

#if !defined(OSFREE)
		bool MountPartitionFat(const char drive, const int src_bios_disk) {
			unsigned char driveIndex = drive - 'A';

			/* NTS: IBM PC systems: Hard disk partitions must start at C: or higher.
			 *      PC-98 systems: Any drive letter is valid, A: can be a hard drive. */
			if ((!IS_PC98_ARCH && driveIndex < 2) || driveIndex >= 26) {
				WriteOut(MSG_Get("PROGRAM_IMGMOUNT_INVALID_LETTER"));
				return false;
			}

			if (Drives[driveIndex]) {
				WriteOut(MSG_Get("PROGRAM_IMGMOUNT_ALREADY_MOUNTED"));
				return false;
			}

			if (src_bios_disk < 2/*no, don't allow partitions on floppies!*/ || src_bios_disk >= MAX_DISK_IMAGES || imageDiskList[src_bios_disk] == NULL) {
				WriteOut(MSG_Get("PROGRAM_IMGMOUNT_NOT_ASSIGNED"));
				return false;
			}

			/* FIXME: IMGMOUNT and MOUNT -u are so hard-coded around C: and BIOS device indexes that some confusion may happen
			 *        if a partition is C: mounted from, say, BIOS device 0x81 and the wrong thing may get unmounted and detached.
			 *        So for sanity reasons, do not allow mounting to a drive letter if a BIOS disk image WOULD normally be
			 *        associated with it. This is a mess inherited from back when this code forked from DOSBox SVN, because
			 *        DOSBox SVN makes these hardcoded assumptions. */
			if (driveIndex < MAX_DISK_IMAGES && imageDiskList[driveIndex] != NULL) {
				WriteOut(MSG_Get("PROGRAM_IMGMOUNT_CHOOSE_LETTER"));
				return false;
			}

			DOS_Drive* newDrive = new fatDrive(imageDiskList[src_bios_disk], options);
			if (!(dynamic_cast<fatDrive*>(newDrive))->created_successfully) {
				WriteOut(MSG_Get("PROGRAM_IMGMOUNT_CANT_CREATE"));
				return false;
			}

			newDrive->partitionMount = true;
			AddToDriveManager(drive, newDrive, 0xF0);
			DOS_EnableDriveMenu(drive);

			lastmount = drive;
			return true;
		}
#endif

#if !defined(OSFREE)
		bool MountElToritoFat(const char drive, const Bitu sizes[], const char el_torito_cd_drive, const unsigned long el_torito_floppy_base, const unsigned char el_torito_floppy_type) {
			unsigned char driveIndex = drive - 'A';

			(void)sizes;//UNUSED

			if (driveIndex > 1) {
				WriteOut(MSG_Get("PROGRAM_IMGMOUNT_INVALID_LETTER"));
				return false;
			}

			if (Drives[driveIndex]) {
				WriteOut(MSG_Get("PROGRAM_IMGMOUNT_ALREADY_MOUNTED"));
				return false;
			}

			imageDisk * newImage = new imageDiskElToritoFloppy((unsigned char)el_torito_cd_drive, el_torito_floppy_base, el_torito_floppy_type);
			newImage->Addref();

			DOS_Drive* newDrive = new fatDrive(newImage, options);
			if (!(dynamic_cast<fatDrive*>(newDrive))->created_successfully) {
				WriteOut(MSG_Get("PROGRAM_IMGMOUNT_CANT_CREATE"));
				newImage->Release(); //fatDrive calls Addref, and this will release newImage if fatDrive doesn't use it
				return false;
			}
			newImage->Release(); //fatDrive calls Addref, and this will release newImage if fatDrive doesn't use it

			AddToDriveManager(drive, newDrive, 0xF0);
			AttachToBiosByLetter(newImage, drive);
			DOS_EnableDriveMenu(drive);

			lastmount = drive;
			if (!qmount) WriteOut(MSG_Get("PROGRAM_MOUNT_STATUS_ELTORITO"), drive);

			return true;
		}
#endif

		bool unformatted = false;
		bool unsupported_ext = false;
		int  path_no;

#if !defined(OSFREE)
		bool MountFat(Bitu sizes[], const char drive, const bool isHardDrive, const std::string &str_size, const std::vector<std::string> &paths, const signed char ide_index, const bool ide_slave, const int reserved_cylinders, bool roflag) {
			(void)reserved_cylinders;
			if (Drives[drive - 'A']) {
				WriteOut(MSG_Get("PROGRAM_IMGMOUNT_ALREADY_MOUNTED"));
				return false;
			}

			for (auto i=options.begin();i!=options.end();i++) {
				if ((*i) == "int13") {
					char buf[32];

					if (drive >= 'C')
						sprintf(buf,"=%u",drive+0x80-'C');
					else
						sprintf(buf,"=%u",drive-'A');

					(*i) += buf;
				}
			}

			bool imgsizedetect = isHardDrive && sizes[0] == 0;
			int mediaid = -1;

			std::vector<DOS_Drive*> imgDisks;
			std::vector<std::string>::size_type i;
			std::vector<DOS_Drive*>::size_type ct;

			for (i = 0; i < paths.size(); i++) {
				const char* errorMessage = NULL;
				imageDisk* vhdImage = NULL;
				imageDisk* newImage = NULL;
				bool ro=false;

				//detect hard drive geometry
				if (paths[i] == "empty") {
					errorMessage = "empty file not supported for drive letter mount\n";
				}
				else if (imgsizedetect) {
					bool skipDetectGeometry = false;
					sizes[0] = 0;
					sizes[1] = 0;
					sizes[2] = 0;
					sizes[3] = 0;

					/* .HDI images contain the geometry explicitly in the header. */
					if (str_size.size() == 0) {
						const char *ext = strrchr(paths[i].c_str(), '.');
						if (ext != NULL) {
							if (!strcasecmp(ext, ".hdi")) {
								skipDetectGeometry = true;
							}
							else if (!strcasecmp(ext, ".nhd")) {
								skipDetectGeometry = true;
							}
							else if (!strcasecmp(ext, ".nfd")) {
								skipDetectGeometry = true;
							}
							//for all vhd files where the system will autodetect the chs values,
							else if (!strcasecmp(ext, ".vhd")) {
								ro=wpcolon&&paths[i].length()>1&&paths[i].c_str()[0]==':';
								//load the file with imageDiskVHD, which supports fixed/dynamic/differential disks
								imageDiskVHD::ErrorCodes ret = imageDiskVHD::Open(ro?paths[i].c_str()+1:paths[i].c_str(), ro||roflag, &vhdImage);
								switch (ret) {
									case imageDiskVHD::UNSUPPORTED_WRITE:
										options.emplace_back("readonly");
									case imageDiskVHD::OPEN_SUCCESS: {
										skipDetectGeometry = true;
										const imageDiskVHD* vhdDisk = dynamic_cast<imageDiskVHD*>(vhdImage);
										if (vhdDisk != NULL) {
											LOG_MSG("VHD image detected SS,S,H,C: %u,%u,%u,%u",
												(uint32_t)vhdDisk->sector_size, (uint32_t)vhdDisk->sectors, (uint32_t)vhdDisk->heads, (uint32_t)vhdDisk->cylinders);
											if (vhdDisk->cylinders>1023) LOG_MSG("WARNING: cylinders>1023, INT13 will not work unless extensions are used");
											if(vhdDisk->GetVHDType() == imageDiskVHD::VHD_TYPE_FIXED) LOG_MSG("VHD is a fixed image");
											if(vhdDisk->GetVHDType() == imageDiskVHD::VHD_TYPE_DYNAMIC) LOG_MSG("VHD is a dynamic image");
											if(vhdDisk->GetVHDType() == imageDiskVHD::VHD_TYPE_DIFFERENCING) LOG_MSG("VHD is a differencing image");
										}
										break;
									}
									case imageDiskVHD::ERROR_OPENING:
										errorMessage = MSG_Get("VHD_ERROR_OPENING"); break;
									case imageDiskVHD::INVALID_DATA:
										errorMessage = MSG_Get("VHD_INVALID_DATA"); break;
									case imageDiskVHD::UNSUPPORTED_TYPE:
										errorMessage = MSG_Get("VHD_UNSUPPORTED_TYPE"); break;
									case imageDiskVHD::ERROR_OPENING_PARENT:
										errorMessage = MSG_Get("VHD_ERROR_OPENING_PARENT"); break;
									case imageDiskVHD::PARENT_INVALID_DATA:
										errorMessage = MSG_Get("VHD_PARENT_INVALID_DATA"); break;
									case imageDiskVHD::PARENT_UNSUPPORTED_TYPE:
										errorMessage = MSG_Get("VHD_PARENT_UNSUPPORTED_TYPE"); break;
									case imageDiskVHD::PARENT_INVALID_MATCH:
										errorMessage = MSG_Get("VHD_PARENT_INVALID_MATCH"); break;
									case imageDiskVHD::PARENT_INVALID_DATE:
										errorMessage = MSG_Get("VHD_PARENT_INVALID_DATE"); break;
									default: break;
								}
							}
							else if(!strcasecmp(ext, ".qcow2")) {
								ro = wpcolon && paths[i].length() > 1 && paths[i].c_str()[0] == ':';
								const char* fname = ro ? paths[i].c_str() + 1 : paths[i].c_str();
								FILE* newDisk = fopen_lock(fname, ro ? "rb" : "rb+", ro);
								if(!newDisk) {
									if(!qmount) WriteOut(MSG_Get("PROGRAM_IMGMOUNT_OPEN_ERROR"), fname);
									return false;
								}
								QCow2Image::QCow2Header qcow2_header = QCow2Image::read_header(newDisk);
								// uint64_t sectors; /* unused */
								sizes[0] = 512; // default sector size
								if(qcow2_header.magic == QCow2Image::magic && (qcow2_header.version == 2 || qcow2_header.version == 3)) {
									uint32_t cluster_size = 1u << qcow2_header.cluster_bits;
									if((sizes[0] < 512) || ((cluster_size % sizes[0]) != 0)) {
										WriteOut(MSG_Get("PROGRAM_IMGMOUNT_INVALID_SECTORSIZE"), cluster_size);
										return false;
									}
									skipDetectGeometry = true;
                                    DetectQCow2Geometry(qcow2_header, newDisk, fname, sizes);
									setbuf(newDisk, NULL);
									newImage = new QCow2Disk(qcow2_header, newDisk, fname, qcow2_header.size, (uint32_t)sizes[0], (qcow2_header.size > 2880 * 1024));
									if(newImage) {
										LOG_MSG("IMGMOUNT: qcow2 image mounted (experimental)");
                                        newImage->Set_Geometry(sizes[2], sizes[3], sizes[1], sizes[0]);
										uint64_t LBA = newImage->getLBA();
										if(!int13_enable_48bitLBA && (LBA > 0x0FFFFFFF))
											LOG_MSG("Warning: Disk size (%lf GB) exceeds 128GB limit for 28-bit LBA. You may need to enable 48-bit LBA support.", (double)newImage->LBA * 512.0 / (1024.0 * 1024 * 1024));
									}
								}
								else {
									WriteOut(MSG_Get("PROGRAM_IMGMOUNT_QCOW2_INVALID"), fname);
									fclose(newDisk);
									newImage = NULL;
								}
							}
							else if (!strcasecmp(ext,".img") || !strcasecmp(ext,".ima")){ // Raw MFM image format is typically .img or .ima
								unsupported_ext = false;
							}
							else {
								LOG_MSG("IMGMOUNT: Perhaps unsupported extension %s", ext);
								unsupported_ext = true;
								path_no = i;
							}
						}
					}
					if (!skipDetectGeometry && !DetectGeometry(NULL, paths[i].c_str(), sizes)) {
						errorMessage = MSG_Get("PROGRAM_IMGMOUNT_GEOMETRY_ERROR");
					}
				}

				if (!errorMessage) {
					DOS_Drive* newDrive = NULL;
					if (vhdImage) {
						newDrive = new fatDrive(vhdImage, options);
						snprintf(newDrive->info, sizeof(newDrive->info), "fatDrive %s", ro?paths[i].c_str()+1:paths[i].c_str());
						vhdImage = NULL;
					}
					else if(newImage) {
						newDrive = new fatDrive(newImage, options);
						snprintf(newDrive->info, sizeof(newDrive->info), "fatDrive %s", ro ? paths[i].c_str() + 1 : paths[i].c_str());
						LOG_MSG("IMGMOUNT: qcow2 image mounted (experimental)");
						LOG_MSG("IMGMOUNT: qcow2 SS,S,H,C: %u,%u,%u,%u",
							(uint32_t)newImage->sector_size, (uint32_t)newImage->sectors, (uint32_t)newImage->heads, (uint32_t)newImage->cylinders);
						newImage = NULL;
					}
					else {
						if (roflag) options.emplace_back("readonly");
						newDrive = new fatDrive(paths[i].c_str(), (uint32_t)sizes[0], (uint32_t)sizes[1], (uint32_t)sizes[2], (uint32_t)sizes[3], options);
					}
					imgDisks.push_back(newDrive);
					fatDrive* fdrive=dynamic_cast<fatDrive*>(newDrive);
					if (!fdrive->created_successfully) {
						errorMessage = MSG_Get("PROGRAM_IMGMOUNT_CANT_CREATE");
						if (fdrive->req_ver_major>0) {
							static char ver_msg[150];
							sprintf(ver_msg, MSG_Get("PROGRAM_IMGMOUNT_DOS_VERSION"), fdrive->req_ver_major, fdrive->req_ver_minor, errorMessage);
							errorMessage = ver_msg;
						}
					} else {
						if (imgDisks.size() == 1) mediaid = (int)((unsigned char)fdrive->GetMediaByte());
						if ((vhdImage&&ro)||roflag) fdrive->readonly=true;
					}
					unformatted = fdrive->unformatted;
				}
				if (errorMessage) {
					if (!qmount) WriteOut(errorMessage);
					for (ct = 0; ct < imgDisks.size(); ct++) {
						delete imgDisks[ct];
					}
					return false;
				}
			}

			AddToDriveManager(drive, imgDisks, (mediaid >= 0xF0) ? mediaid : (isHardDrive ? 0xF8 : 0xF0));
			DOS_EnableDriveMenu(drive);

			std::string tmp(wpcolon&&paths[0].length()>1&&paths[0].c_str()[0]==':'?paths[0].substr(1):paths[0]);
			for (i = 1; i < paths.size(); i++) {
				tmp += "; " + (wpcolon&&paths[i].length()>1&&paths[i].c_str()[0]==':'?paths[i].substr(1):paths[i]);
			}
			lastmount = drive;
			if (!qmount) WriteOut(MSG_Get("PROGRAM_MOUNT_STATUS_2"), drive, tmp.c_str());
			if (unformatted) {
				if(!qmount) WriteOut(MSG_Get("PROGRAM_MOUNT_NOT_FORMATTED"));
				LOG_MSG("IMGMOUNT: Drive %c not formatted", drive);
			}
			if (unsupported_ext) {
				const char *ext = strrchr(paths[path_no].c_str(), '.');
				if (ext != NULL) {
					if(!qmount) WriteOut(MSG_Get("PROGRAM_MOUNT_UNSUPPORTED_EXT"), ext);
					LOG_MSG("Unsupported extension %s: Mounted as raw IMG image.", ext);
				}
			}
			unsigned char driveIndex = drive-'A';
			if (imgDisks.size() == 1 || (imgDisks.size() > 1 && driveIndex < 2 && (swapInDisksSpecificDrive == driveIndex || swapInDisksSpecificDrive == -1))) {
				imageDisk* image = ((fatDrive*)imgDisks[0])->loadedDisk;
				if (AttachToBiosAndIdeByLetter(image, drive, (unsigned char)ide_index, ide_slave)) {
					if (swapInDisksSpecificDrive == driveIndex || swapInDisksSpecificDrive == -1) {
						for (size_t si=0;si < MAX_SWAPPABLE_DISKS;si++) {
							if (diskSwap[si] != NULL) {
								diskSwap[si]->Release();
								diskSwap[si] = NULL;
							}
						}
						swapInDisksSpecificDrive = -1;
						if (paths.size() > 1) {
							/* slot 0 is the image we already assigned */
							diskSwap[0] = image;
							diskSwap[0]->Addref();
							swapPosition = 0;
							swapInDisksSpecificDrive = driveIndex;

							for (size_t si=1;si < MAX_SWAPPABLE_DISKS && si < paths.size();si++) {
								imageDisk *img = ((fatDrive*)imgDisks[si])->loadedDisk;
								diskSwap[si] = img;
								diskSwap[si]->Addref();
							}
						}
					}
				}

				/* now that the image is attached to INT 13h the INT 13 image can use it now */
				if (image->class_id == imageDisk::ID_INT13) {
					imageDiskINT13Drive *x = (imageDiskINT13Drive*)image;
					x->enable_int13 = true;
					LOG(LOG_MISC,LOG_DEBUG)("INT 13 image enabling calling");
				}
			}

			/* if the user attached the disk with IMGMOUNT, then clear the disk change signal.
			 * some expect INT 13h calls to succeed right away while running within the DOSBox-X DOS environment,
			 * including FS.COM on a booter copy of Microsoft Flight Simulator 2 */
			if (driveIndex <= 1)
				imageDiskChange[driveIndex] = false;

			return true;
		}
#endif

#if !defined(OSFREE)
		imageDisk* MountImageNoneRam(Bitu sizes[], const int reserved_cylinders, const bool forceFloppy) {
			imageDiskMemory* dsk = CreateRamDrive(sizes, reserved_cylinders, forceFloppy, this);
			if (dsk == NULL) return NULL;
			//formatting might fail; just log the failure and continue
			uint8_t ret = dsk->Format();
			if (ret != 0x00) {
				LOG_MSG("Warning: could not format RAM drive - error code %u\n", (unsigned int)ret);
			}
			return dsk;
		}
#endif

#if !defined(OSFREE)
		bool MountRam(Bitu sizes[], const char drive, const signed char ide_index, const bool ide_slave, bool roflag) {
			if (Drives[drive - 'A']) {
				WriteOut(MSG_Get("PROGRAM_IMGMOUNT_ALREADY_MOUNTED"));
				return false;
			}

			//by default, make a floppy disk if A: or B: is specified (still makes a hard drive if not a recognized size)
			imageDiskMemory* dsk = CreateRamDrive(sizes, 0, (drive - 'A') < 2 && sizes[0] == 0, this);
			if (dsk == NULL) return false;
			if (dsk->Format() != 0x00) {
				WriteOut(MSG_Get("PROGRAM_IMGMOUNT_CANT_CREATE"));
				delete dsk;
				return false;
			}
			dsk->Addref();
			DOS_Drive* newDrive = new fatDrive(dsk, options);
			if (roflag) newDrive->readonly=true;
			dsk->Release();
			if (!(dynamic_cast<fatDrive*>(newDrive))->created_successfully) {
				WriteOut(MSG_Get("PROGRAM_IMGMOUNT_CANT_CREATE"));
				delete newDrive; //this executes dsk.Release() which executes delete dsk
				return false;
			}

			AddToDriveManager(drive, newDrive, dsk->hardDrive ? 0xF8 : 0xF0);
			DOS_EnableDriveMenu(drive);

			lastmount = drive;
			if (!qmount) WriteOut(MSG_Get("PROGRAM_MOUNT_STATUS_RAMDRIVE"), drive);

			AttachToBiosAndIdeByLetter(dsk, drive, (unsigned char)ide_index, ide_slave);

			return true;
		}
#endif

		void AddToDriveManager(const char drive, DOS_Drive* imgDisk, const uint8_t mediaid) const {
			std::vector<DOS_Drive*> imgDisks = { imgDisk };
			AddToDriveManager(drive, imgDisks, mediaid);
		}

		void AddToDriveManager(const char drive, const std::vector<DOS_Drive*> &imgDisks, const uint8_t mediaid) const {
			std::vector<DOS_Drive*>::size_type ct;

			// Update DriveManager
			for (ct = 0; ct < imgDisks.size(); ct++) {
				DriveManager::AppendDisk(drive - 'A', imgDisks[ct]);
			}
			DriveManager::InitializeDrive(drive - 'A');

			// Set the correct media byte in the table
			mem_writeb(Real2Phys(dos.tables.mediaid) + ((unsigned int)drive - 'A') * dos.tables.dpb_size, mediaid);

			/* Command uses dta so set it to our internal dta */
			RealPt save_dta = dos.dta();
			dos.dta(dos.tables.tempdta);

			for (ct = 0; ct < imgDisks.size(); ct++) {
				DriveManager::CycleDisks(drive - 'A', (ct == (imgDisks.size() - 1)));

				char root[7] = { drive, ':', '\\', '*', '.', '*', 0 };
				DOS_FindFirst(root, DOS_ATTR_VOLUME); // force obtaining the label and saving it in dirCache
			}
			dos.dta(save_dta);

		}

		bool DetectGeometry(FILE * file, const char* fileName, Bitu sizes[]) {
			bool yet_detected = false, readonly = wpcolon&&strlen(fileName)>1&&fileName[0]==':';
			FILE * diskfile = file==NULL?fopen64(readonly?fileName+1:fileName, "rb"):file;
#if defined(WIN32)
			if (!diskfile && file==NULL) {
				const host_cnv_char_t* host_name = CodePageGuestToHost(readonly?fileName+1:fileName);
				if (host_name != NULL) diskfile = _wfopen(host_name, L"rb");
			}
#endif
			if (!diskfile) {
				if (!qmount) WriteOut(MSG_Get("PROGRAM_IMGMOUNT_INVALID_IMAGE"));
				return false;
			}
			fseeko64(diskfile, 0L, SEEK_END);
			uint32_t fcsize = (uint32_t)(ftello64(diskfile) / 512L);
			uint8_t buf[512];
#if 0       // VHD pseudo geometry should be avoided always!
            // New VHD driver is capable of MBR/BPB analysis.

			// check for vhd signature
			fseeko64(diskfile, -512, SEEK_CUR);
			if (fread(buf, sizeof(uint8_t), 512, diskfile)<512) {
				fclose(diskfile);
				if (!qmount) WriteOut(MSG_Get("PROGRAM_IMGMOUNT_INVALID_IMAGE"));
				return false;
			}
			if (!strcmp((const char*)buf, "conectix")) {
				fcsize--;   // skip footer (512 bytes)
				sizes[0] = 512; // sector size
				sizes[1] = buf[0x3b];   // sectors
				sizes[2] = buf[0x3a];   // heads
				sizes[3] = SDL_SwapBE16((uint16_t)(*(int16_t*)(buf + 0x38)));    // cylinders

				// Do translation (?)
				while ((sizes[2] < 128u) && (sizes[3] > 1023u)) {
					sizes[2] <<= 1u;
					sizes[3] >>= 1u;
				}

				if (sizes[3]>1023) {
					// Set x/255/63
					sizes[2] = 255;
					sizes[3] = fcsize / sizes[2] / sizes[1];
				}

				LOG_MSG("VHD image detected: %u,%u,%u,%u",
						(unsigned int)sizes[0], (unsigned int)sizes[1], (unsigned int)sizes[2], (unsigned int)sizes[3]);
				if (sizes[3]>1023) LOG_MSG("WARNING: cylinders>1023, INT13 will not work unless extensions are used");
				yet_detected = true;
			}
#endif
			fseeko64(diskfile, 0L, SEEK_SET);
			if (fread(buf, sizeof(uint8_t), 512, diskfile)<512) {
				fclose(diskfile);
				if (!qmount) WriteOut(MSG_Get("PROGRAM_IMGMOUNT_INVALID_IMAGE"));
				return false;
			}
			if (file==NULL) fclose(diskfile);
			// check MBR signature for unknown images
			if (!yet_detected && ((buf[510] != 0x55) || (buf[511] != 0xaa))) {
				if (!qmount) WriteOut(MSG_Get("PROGRAM_IMGMOUNT_INVALID_GEOMETRY"));
				return false;
			}
			// check MBR partition entry 1
			if (!yet_detected)
				yet_detected = DetectMFMsectorPartition(buf, fcsize, sizes);

			// Try bximage disk geometry
			// bximage flat images should already be detected by
			// DetectMFMSectorPartition(), not sure what this adds...
			if (!yet_detected) {
				yet_detected = DetectBximagePartition(fcsize, sizes);
			}

			uint8_t ptype = buf[0x1c2]; // Location of DOS 3.3+ partition type
			bool assume_lba = false;

			/* If the first partition is a Windows 95 FAT32 (LBA) type partition, and we failed to detect,
			 * then assume LBA and make up a geometry */
			if (!yet_detected && (ptype == 0x0C/*FAT32+LBA*/ || ptype == 0x0E/*FAT16+LBA*/)) {
				yet_detected = 1;
				assume_lba = true;
				LOG_MSG("Failed to autodetect geometry, assuming LBA approximation based on first partition type (FAT with LBA)");
			}

			/* If the MBR has only a partition table, but the part that normally contains executable
			 * code is all zeros. To avoid false negatives, check only the first 0x20 bytes since
			 * at boot time executable code must reside there to do something, and many of these
			 * disk images while they ARE mostly zeros, do have some extra nonzero bytes immediately
			 * before the partition table at 0x1BE.
			 *
			 * Modern FAT32 generator tools and older digital cameras will format FAT32 like this.
			 * These tools are unlikely to support non-LBA disks.
			 *
			 * To avoid false positives, the partition type has to be something related to FAT */
			if (!yet_detected && (ptype == 0x01 || ptype == 0x04 || ptype == 0x06 || ptype == 0x0B || ptype == 0x0C || ptype == 0x0E)) {
				/* buf[] still contains MBR */
				unsigned int i=0;
				while (i < 0x20 && buf[i] == 0) i++;
				if (i == 0x20) {
					yet_detected = 1;
					assume_lba = true;
					LOG_MSG("Failed to autodetect geometry, assuming LBA approximation based on first partition type (FAT-related) and lack of executable code in the MBR");
				}
			}

			/* If we failed to detect, but the disk image is 4GB or larger, make up a geometry because
			 * IDE drives by that point were pure LBA anyway and supported C/H/S for the sake of
			 * backward compatibility anyway. fcsize is in 512-byte sectors. */
			if (!yet_detected && fcsize >= ((4ull*1024ull*1024ull*1024ull)/512ull)) {
				yet_detected = 1;
				assume_lba = true;
				LOG_MSG("Failed to autodetect geometry, assuming LBA approximation based on size");
			}

			if (yet_detected && assume_lba) {
				sizes[0] = 512;
				sizes[1] = 63;
				sizes[2] = 255;
				{
					const Bitu d = sizes[1]*sizes[2];
					sizes[3] = (fcsize + d - 1) / d; /* round up */
				}
			}

			if (yet_detected) {
				//"Image geometry auto detection: -size %u,%u,%u,%u\r\n",
				//sizes[0],sizes[1],sizes[2],sizes[3]);
				if (!qmount) WriteOut(MSG_Get("PROGRAM_IMGMOUNT_AUTODET_VALUES"), sizes[0], sizes[1], sizes[2], sizes[3]);
				return true;
			}
			else {
				if (!qmount) WriteOut(MSG_Get("PROGRAM_IMGMOUNT_INVALID_GEOMETRY"));
				return false;
			}
		}

		void DetectGeometry(Bitu sizes[], uint64_t currentSize) {
			if(!sizes) return;

			const uint16_t sector_size = 512;
			uint64_t totalSectors = currentSize / sector_size;

			uint32_t sectorsPerTrack;
			uint32_t heads;
			uint32_t cylinderTimesHeads = 0;

			if(totalSectors > 65535ULL * 16ULL * 255ULL)
				totalSectors = 65535ULL * 16ULL * 255ULL; // cap total sectors to max supported by CHS

			if(totalSectors > 65535ULL * 16ULL * 63ULL){
				sectorsPerTrack = 255;
				heads = 16;
			}
			else {
				sectorsPerTrack = 63;
				cylinderTimesHeads = (uint32_t)(totalSectors / sectorsPerTrack);
				heads = (cylinderTimesHeads + 1023) / 1024;
			}

			cylinderTimesHeads = totalSectors / sectorsPerTrack;

			if(heads < 4) heads = 4;
			if(heads > 16 || (cylinderTimesHeads >= (heads * 1024))) {
				heads = 16;
			}

			sizes[3] = (uint16_t)(cylinderTimesHeads / heads); // cylinders
			sizes[2] = heads;
			sizes[1] = sectorsPerTrack;
			sizes[0] = sector_size;
		}

		void DetectQCow2Geometry(QCow2Image::QCow2Header& qcow2_header, FILE* qcow2File, const char* imageName, Bitu sizes[]) {
			if (!sizes) return;

			uint8_t buf[512] = {};
			QCow2Image qcowImage(qcow2_header, qcow2File, imageName, 512);
			const uint64_t sectors = qcow2_header.size / 512;
			const uint32_t fcsize = sectors > MAXU32 ? MAXU32 : (uint32_t)sectors;

			if (qcowImage.read_sector(0, buf) == 0 &&
				buf[510] == 0x55 && buf[511] == 0xaa &&
				DetectMFMsectorPartition(buf, fcsize, sizes)) {
				return;
			}

			DetectGeometry(sizes, qcow2_header.size); // auto-detect physical geometry (IDE CHS) based on qcow2_header.size
		}

		bool DetectMFMsectorPartition(uint8_t buf[], uint32_t fcsize, Bitu sizes[]) const {
			// This is used for plain MFM sector format as created by IMGMAKE
			// It tries to find the first partition. Addressing is in CHS format.
			/* Offset   | Length    | Description
			 * +0       | 1 byte    | 80 hex = active, 00 = inactive
			 * +1       | 3 bytes   | CHS of first sector in partition
			 * +4       | 1 byte    | partition type
			 * +5       | 3 bytes   | CHS of last sector in partition
			 * +8       | 4 bytes   | LBA of first sector in partition
			 * +C       | 4 bytes   | Number of sectors in partition. 0 may mean, use LBA
			 */
			uint8_t starthead = 0; // start head of partition
			uint8_t startsect = 0; // start sector of partition
			uint16_t startcyl = 0; // start cylinder of partition
			//uint8_t ptype = 0;     // Partition Type
			uint16_t endcyl = 0;   // end cylinder of partition
			uint8_t heads = 0;     // heads in partition
			uint8_t sectors = 0;   // sectors per track in partition
			uint32_t pe1_size = host_readd(&buf[0x1ca]);
			if ((uint32_t)host_readd(&buf[0x1fa]) != 0) {     // DOS 2.0-3.21 partition table
				pe1_size = host_readd(&buf[0x1fa]);
				starthead = buf[0x1ef];
				startsect = (buf[0x1f0] & 0x3fu) - 1u;
				startcyl = (unsigned char)buf[0x1f1] | (unsigned int)((buf[0x1f0] & 0xc0) << 2u);
				endcyl = (unsigned char)buf[0x1f5] | (unsigned int)((buf[0x1f4] & 0xc0) << 2u);
				//ptype = buf[0x1f2];
				heads = buf[0x1f3] + 1u;
				sectors = buf[0x1f4] & 0x3fu;
			} else if (pe1_size != 0) {                     // DOS 3.3+ partition table, starting at 0x1BE
				starthead = buf[0x1bf];
				startsect = (buf[0x1c0] & 0x3fu) - 1u;
				startcyl = (unsigned char)buf[0x1c1] | (unsigned int)((buf[0x1c0] & 0xc0) << 2u);
				endcyl = (unsigned char)buf[0x1c5] | (unsigned int)((buf[0x1c4] & 0xc0) << 2u);
				//ptype = buf[0x1c2];
				heads = buf[0x1c3] + 1u;
				sectors = buf[0x1c4] & 0x3fu;
			}
			if (pe1_size != 0) {
				uint32_t part_start = startsect + sectors * starthead +
					startcyl * sectors * heads;
				uint32_t part_end = heads * sectors * endcyl;
				uint32_t part_len = part_end - part_start;
				// partition start/end sanity check
				// partition length should not exceed file length
				// real partition size can be a few cylinders less than pe1_size
				// if more than 1023 cylinders see if first partition fits
				// into 1023, else bail.
				if (/*(part_len<0) always false because unsigned || */(part_len > pe1_size) || (pe1_size > fcsize) ||
						((pe1_size - part_len) / (sectors*heads)>2u) ||
						((pe1_size / (heads*sectors))>1023u)) {
					//LOG_MSG("start(c,h,s) %u,%u,%u",startcyl,starthead,startsect);
					//LOG_MSG("endcyl %u heads %u sectors %u",endcyl,heads,sectors);
					//LOG_MSG("psize %u start %u end %u",pe1_size,part_start,part_end);
				} else {
					sizes[0] = 512; sizes[1] = sectors;
					sizes[2] = heads; sizes[3] = (uint16_t)(fcsize / (heads*sectors));
					if (sizes[3]>1023) sizes[3] = 1023;
					return true;
				}
			}
			return false;
		}

		bool DetectBximagePartition(uint32_t fcsize, Bitu sizes[]) const {
			// Try bximage disk geometry
			uint32_t cylinders = fcsize / (16 * 63);
			// Int13 only supports up to 1023 cylinders
			// For mounting unknown images we could go up with the heads to 255
			if ((cylinders * 16 * 63 == fcsize) && (cylinders<1024)) {
				sizes[0] = 512; sizes[1] = 63; sizes[2] = 16; sizes[3] = cylinders;
				return true;
			}
			return false;
		}

		bool MountIsoAllowReplace(const char drive) {
			// replacement is allowed if the drive doesn't exist, obviously
			if (!Drives[drive - 'A']) return true;

			// replacement not allowed if not wanted
			if (!opt_replace) return false;

			// you may only replace the drive with an ISO image if the drive is already an ISO image
			isoDrive *isodrv = dynamic_cast<isoDrive*>(Drives[drive - 'A']);
			if (isodrv) return true;

			return false;
		}

	public:
		bool MountIsoToDeviceSpec(const std::string &device_spec, const std::string &device_spec_opts, const std::vector<std::string> &paths) {
			std::vector<CDROM_Interface*> cds;
			bool ok = true;

			if (paths.empty()) return false;

			MSCDEX_SetCDInterface(CDROM_USE_SDL, -1);
			for (unsigned int i=0; i < paths.size(); i++) {
				CDROM_Interface *cdrom = NULL;

				if (CDROM_AllocateInterface(paths[i].c_str(),forceCD,0xFFFF/*invalid subunit*/,&cdrom))/*Addrefs*/ {
					ok = false;
					break;
				}
				if (cdrom == NULL) {
					ok = false;
					break;
				}

				cds.push_back(cdrom);
			}

			if (ok) {
				if (device_spec == "ide") {
					ok = IDE_CDROM_Attach(device_spec_opts,cds,opt_replace);
				}
				else if (device_spec == "scsi") {
					const int id = SCSI_ParseID(device_spec_opts);
					ok = id >= 0 && IDE_CDROM_Attach(IDE_SCSI_INDEX(id),IDE_SCSI_SLAVE(id),cds,opt_replace);
				}
				else if (device_spec == "sata") {
					const int port = SATA_ParsePort(device_spec_opts);
					ok = port >= 0 && IDE_CDROM_Attach(IDE_SATA_INDEX(port),false,cds,opt_replace);
				}
				else if (device_spec == "usb") {
					const int place = USB_ParsePort(device_spec_opts);
					ok = place >= 0 && IDE_CDROM_Attach(IDE_USB_INDEX(place),false,cds,opt_replace);
				}
				else {
					ok = false;
				}
			}

			for (unsigned int i=0; i < cds.size(); i++) {
				if (cds[i]) {
					cds[i]->Release();
					cds[i] = NULL;
				}
			}
			cds.clear();

			if (ok) return true;

			WriteOut("Unable to attach to %s:%s\n",device_spec.c_str(),device_spec_opts.c_str());
			return false;
		}
		bool MountIso(const char drive, const std::vector<std::string> &paths, signed char ide_index, bool ide_slave, bool is_menu = true) {
			//If mounting while a guest OS is active, you may ONLY replace an ISO with an ISO! You may not mount a new drive!
			if (dos_kernel_disabled) {
				if (Drives[drive - 'A']) {
					if (dynamic_cast<isoDrive*>(Drives[drive - 'A']) == NULL)/*if not isoDrive, then no*/
						return false;
				}
			}
#if defined(MACOSX)
			auto MSGX = MSG_GetUTF8;
#else
			auto MSGX = MSG_Get;
#endif
			//mount cdrom
			if (Drives[drive - 'A']) {
				//For -replace, the drive to replace must be a CD-ROM drive already, or else don't allow it!
				if (!MountIsoAllowReplace(drive)) {
					if(is_menu || dos_kernel_disabled) {
						std::string title = MSGX("ERROR");
						std::string str(1, drive);
						std::string drive_warn;
						drive_warn = formatString(MSGX("PROGRAM_IMGMOUNT_ALREADY_MOUNTED"));
#if defined(MACOSX)
						tinyfd_messageBox(title.c_str(), drive_warn.c_str(), "ok", "info", 1);
#else
						systemmessagebox(title.c_str(), drive_warn.c_str(), "ok", "info", 1);
#endif
					}
					else if (!dos_kernel_disabled) WriteOut(MSG_Get("PROGRAM_IMGMOUNT_ALREADY_MOUNTED"));
					return false;
				}
			}
			if (paths.empty()) {
				return false;
			}
			uint8_t mediaid = 0xF8;
			MSCDEX_SetCDInterface(CDROM_USE_SDL, -1);
			// create new drives for all images
			std::vector<DOS_Drive*> isoDisks;
			std::vector<std::string>::size_type i;
			std::vector<DOS_Drive*>::size_type ct;
			for (i = 0; i < paths.size(); i++) {
				int error = -1;
				DOS_Drive* newDrive = new isoDrive(drive, wpcolon&&paths[i].length()>1&&paths[i].c_str()[0]==':'?paths[i].c_str()+1:paths[i].c_str(), mediaid, error, options);
				isoDisks.push_back(newDrive);
				std::string mscdex_error_msg;
				switch(error) {
					case 0: break;
					case 1: mscdex_error_msg = MSGX("MSCDEX_ERROR_MULTIPLE_CDROMS");  break;
					case 2: mscdex_error_msg = MSGX("MSCDEX_ERROR_NOT_SUPPORTED");    break;
					case 3: mscdex_error_msg = MSGX("MSCDEX_ERROR_OPEN");             break;
					case 4: mscdex_error_msg = MSGX("MSCDEX_TOO_MANY_DRIVES");        break;
					case 5: mscdex_error_msg = MSGX("MSCDEX_LIMITED_SUPPORT");        break;
					case 6: mscdex_error_msg = MSGX("MSCDEX_INVALID_FILEFORMAT");     break;
					default: mscdex_error_msg = MSGX("MSCDEX_UNKNOWN_ERROR");         break;
				}
				// error: clean up and leave
				if (error) {
					for (ct = 0; ct < isoDisks.size(); ct++) {
						delete isoDisks[ct];
					}
					if(is_menu || dos_kernel_disabled) {
						std::string title = MSGX("ERROR");
#if defined(MACOSX)
						tinyfd_messageBox(title.c_str(), mscdex_error_msg.c_str(), "ok", "info", 1);
#else
						systemmessagebox(title.c_str(), mscdex_error_msg.c_str(), "ok", "info", 1);
#endif
					}
					else if(!dos_kernel_disabled) {
						WriteOut(mscdex_error_msg.c_str());
					}
					return false;
				}
			}
			if (opt_replace) DriveManager::ClearDrive(drive - 'A');
			else if (Drives[drive - 'A']) E_Exit("Drives[drive-'A'] is non-null and -replace not specified");
			// Update DriveManager
			for (ct = 0; ct < isoDisks.size(); ct++) {
				DriveManager::AppendDisk(drive - 'A', isoDisks[ct]);
			}
			DriveManager::InitializeDrive(drive - 'A');
			DOS_EnableDriveMenu(drive);

			// Set the correct media byte in the table
			if (!dos_kernel_disabled)
				mem_writeb(Real2Phys(dos.tables.mediaid) + ((unsigned int)drive - 'A') * dos.tables.dpb_size, mediaid);

			// Attach the new drive to IDE controller as ATAPI CD-ROM device, unless replacement mode. (New drives may not be mounted on a booted guest OS.)
			if(!opt_replace && !dos_kernel_disabled) {
				// If no IDE index specified (negative value), try to find an open slot for a CD-ROM drive
				if(ide_index < 0) {
					if(!IDE_controller_occupied(1, false)) { // CD-ROMS default to Secondary master if not occupied
						ide_index = 1;
						ide_slave = false;
					}
				}
				if(ide_index < 0) IDE_Auto(ide_index, ide_slave); // Pick an empty slot if secondary master is occupied
				if(ide_index >= 0)IDE_CDROM_Attach(ide_index, ide_slave, drive - 'A');
				else LOG_MSG("IMGMOUNT: No available IDE slot found to attach CD-ROM drive, drive will be available only as MSCDEX drive letter");
			}
			// for replacement, make sure IDE controller is updated
			if (opt_replace && Drives[drive - 'A']) {
				isoDrive *isodrv = dynamic_cast<isoDrive*>(Drives[drive - 'A']);

				// NTS: Activate() must be called for MSCDEX and IDE emulation to correctly load the new
				//      replacement image. Windows 95 will not see the CD-ROM drive without this!
				//      DriveManager::InitializeDrive() does not call Activate() unless there are multiple
				//      images associated with the drive!
				Drives[drive - 'A']->Activate(); // for MSCDEX and IDE

				if (isodrv && !dos_kernel_disabled)
					isodrv->MediaChangeImmediate(); // for IDE, without the media change delay
				else
					Drives[drive - 'A']->MediaChange(); // for IDE
			}

			// Print status message (success)
			if (!qmount && !dos_kernel_disabled && !is_menu) WriteOut(MSG_Get("MSCDEX_SUCCESS"));
			if (!paths.empty()) {
				std::string tmp(wpcolon&&paths[0].length()>1&&paths[0].c_str()[0]==':'?paths[0].substr(1):paths[0]);
				for (i = 1; i < paths.size(); i++) {
					tmp += "; " + (wpcolon&&paths[i].length()>1&&paths[i].c_str()[0]==':'?paths[i].substr(1):paths[i]);
				}
				lastmount = drive;
				if(is_menu) {
					/* Print message in dialog box if mounted via dropdown menu */
					std::string readonly = mountiro[drive - 'A'] ? "\n(" + std::string(MSGX("READONLY_MODE")) + ")" : "";
					std::string msg = MSGX("PROGRAM_MOUNT_IMAGE");
					std::string image, drive_warn;
					image = std::string(MSGX("DISK_IMAGE"));
					drive_warn = formatString(msg.c_str(), image.c_str(), std::string(1, drive).c_str(), tmp.c_str(), readonly.c_str());
					std::string title = MSGX("INFORMATION");
#if defined(MACOSX)
					tinyfd_messageBox(title.c_str(), drive_warn.c_str(), "ok", "info", 1);
#else
					systemmessagebox(title.c_str(), drive_warn.c_str(), "ok", "info", 1);
#endif
				}
				else if (!qmount && !dos_kernel_disabled) WriteOut(MSG_Get("PROGRAM_MOUNT_STATUS_2"), drive, tmp.c_str());
			}
			else {
				lastmount = drive;
			}
			return true;
		}

	private:
		imageDisk* MountImageNone(const char* fileName, FILE* file, const Bitu sizesOriginal[], const int reserved_cylinders, bool roflag) {
			bool assumeHardDisk = false;
			imageDisk* newImage = nullptr;
			Bitu sizes[4];
			sizes[0] = sizesOriginal[0];
			sizes[1] = sizesOriginal[1];
			sizes[2] = sizesOriginal[2];
			sizes[3] = sizesOriginal[3];

			if (!strcmp(fileName,"empty")) {
				imageDiskEmptyDrive *emd = new imageDiskEmptyDrive();
				if (sizes[0] != 0 && sizes[1] != 0 && sizes[2] != 0 && sizes[3] != 0) {
					emd->sector_size = sizes[0];
					emd->sectors = sizes[1];
					emd->heads = sizes[2];
					emd->cylinders = sizes[3];
					emd->diskSizeK = ((sizes[0]*sizes[1]*sizes[2]*sizes[3])+512)/1024;
					emd->UpdateFloppyType();
				}
				LOG_MSG("Mounted empty C/H/S/sz %u/%u/%u/%u %uKB",
					(unsigned int)emd->cylinders,
					(unsigned int)emd->heads,
					(unsigned int)emd->sectors,
					(unsigned int)emd->sector_size,
					(unsigned int)emd->diskSizeK);
				return emd;
			}

			//check for VHD files
			if (sizes[0] == 0 /* auto detect size */) {
				const char *ext = strrchr(fileName, '.');
				if (ext != NULL) {
					if (!strcasecmp(ext, ".vhd")) {
						bool ro=wpcolon&&strlen(fileName)>1&&fileName[0]==':';
						imageDiskVHD::ErrorCodes ret = imageDiskVHD::Open(ro?fileName+1:fileName, ro||roflag, &newImage);
						switch (ret) {
							case imageDiskVHD::ERROR_OPENING: WriteOut(MSG_Get("VHD_ERROR_OPENING")); break;
							case imageDiskVHD::INVALID_DATA: WriteOut(MSG_Get("VHD_INVALID_DATA")); break;
							case imageDiskVHD::UNSUPPORTED_TYPE: WriteOut(MSG_Get("VHD_UNSUPPORTED_TYPE")); break;
							case imageDiskVHD::ERROR_OPENING_PARENT: WriteOut(MSG_Get("VHD_ERROR_OPENING_PARENT")); break;
							case imageDiskVHD::PARENT_INVALID_DATA: WriteOut(MSG_Get("VHD_PARENT_INVALID_DATA")); break;
							case imageDiskVHD::PARENT_UNSUPPORTED_TYPE: WriteOut(MSG_Get("VHD_PARENT_UNSUPPORTED_TYPE")); break;
							case imageDiskVHD::PARENT_INVALID_MATCH: WriteOut(MSG_Get("VHD_PARENT_INVALID_MATCH")); break;
							case imageDiskVHD::PARENT_INVALID_DATE: WriteOut(MSG_Get("VHD_PARENT_INVALID_DATE")); break;
							case imageDiskVHD::UNSUPPORTED_WRITE: roflag=true; break;
							default: break;
						}
						//LOG_MSG("LBA=%llu",newImage->LBA);
						return newImage;
					}
					else if (!strcasecmp(ext, ".hdi")) {
						assumeHardDisk = true; /* bugfix for HDI images smaller than 2.88MB so that the .hdi file is not mistaken for a floppy disk image */
					}
				}
			}

			uint64_t imagesize;
			/* auto-fill: sector size */
			if (sizes[0] == 0) sizes[0] = 512;

			bool readonly = wpcolon&&strlen(fileName)>1&&fileName[0]==':';
			const char* fname=readonly?fileName+1:fileName;
			FILE *newDisk = file==NULL?fopen_lock(fname, readonly||roflag?"rb":"rb+", roflag):file;
			if (!newDisk) {
				if (!qmount) WriteOut(MSG_Get("PROGRAM_IMGMOUNT_OPEN_ERROR"), fname);
				return NULL;
			}

			QCow2Image::QCow2Header qcow2_header = QCow2Image::read_header(newDisk);

			uint64_t sectors = 0;
			if (qcow2_header.magic == QCow2Image::magic && (qcow2_header.version == 2 || qcow2_header.version == 3)) {
				uint32_t cluster_size = 1u << qcow2_header.cluster_bits;
				if ((sizes[0] < 512) || ((cluster_size % sizes[0]) != 0)) {
					WriteOut(MSG_Get("PROGRAM_IMGMOUNT_INVALID_SECTORSIZE"), cluster_size);
					return nullptr;
				}
                imagesize = (uint32_t)(qcow2_header.size / 1024L);
                setbuf(newDisk, NULL);
                DetectQCow2Geometry(qcow2_header, newDisk, fname, sizes);
				newImage = new QCow2Disk(qcow2_header, newDisk, fname, qcow2_header.size, (uint32_t)sizes[0], (imagesize > 2880));
                newImage->Set_Geometry(sizes[2], sizes[3], sizes[1], sizes[0]); // Obtain logical geometry (BIOS C/H/S) from physical geometry (IDE CHS)
				uint64_t LBA = newImage->getLBA();
				if(!int13_enable_48bitLBA && (LBA > 0x0FFFFFFF))
					LOG_MSG("Warning: Disk size (%lf GB) exceeds 128GB limit for 28-bit LBA. You may need to enable 48-bit LBA support.", (double)LBA * 512.0 / (1024.0 * 1024 * 1024));
			}
			else {
				char tmp[256];

				fseeko64(newDisk, 0L, SEEK_SET);
				size_t readResult = fread(tmp, 256, 1, newDisk); // look for magic signatures
				if (readResult != 1) {
					LOG(LOG_IO, LOG_ERROR) ("Reading error in MountImageNone\n");
					return NULL;
				}

				const char *ext = strrchr(fname,'.');

				if (ext != NULL && !strcasecmp(ext, ".d88")) {
					fseeko64(newDisk, 0L, SEEK_END);
					sectors = (uint64_t)ftello64(newDisk) / (uint64_t)sizes[0];
					imagesize = (uint32_t)(sectors / 2); /* orig. code wants it in KBs */
					setbuf(newDisk, NULL);
					newImage = new imageDiskD88(newDisk, fname, (uint32_t)imagesize, false/*this is a FLOPPY image format*/);
				}
				else if (!memcmp(tmp, "TD\0", 3)) {
					fseeko64(newDisk, 0L, SEEK_END);
					sectors = (uint64_t)ftello64(newDisk) / (uint64_t)sizes[0];
					imagesize = (uint32_t)(sectors / 2); /* orig. code wants it in KBs */
					setbuf(newDisk, NULL);
					newImage = new imageDiskTeledisk(newDisk, fname, (uint32_t)imagesize, false/*this is a FLOPPY image format*/);
				}
				else if (!memcmp(tmp, "VFD1.", 5)) { /* FDD files */
					fseeko64(newDisk, 0L, SEEK_END);
					sectors = (uint64_t)ftello64(newDisk) / (uint64_t)sizes[0];
					imagesize = (uint32_t)(sectors / 2); /* orig. code wants it in KBs */
					setbuf(newDisk, NULL);
					newImage = new imageDiskVFD(newDisk, fname, (uint32_t)imagesize, false/*this is a FLOPPY image format*/);
				}
				else if (!memcmp(tmp,"T98FDDIMAGE.R0\0\0",16)) {
					fseeko64(newDisk, 0L, SEEK_END);
					sectors = (uint64_t)ftello64(newDisk) / (uint64_t)sizes[0];
					imagesize = (uint32_t)(sectors / 2); /* orig. code wants it in KBs */
					setbuf(newDisk, NULL);
					newImage = new imageDiskNFD(newDisk, fname, (uint32_t)imagesize, false/*this is a FLOPPY image format*/, 0);
				}
				else if (!memcmp(tmp,"T98FDDIMAGE.R1\0\0",16)) {
					fseeko64(newDisk, 0L, SEEK_END);
					sectors = (uint64_t)ftello64(newDisk) / (uint64_t)sizes[0];
					imagesize = (uint32_t)(sectors / 2); /* orig. code wants it in KBs */
					setbuf(newDisk, NULL);
					newImage = new imageDiskNFD(newDisk, fname, (uint32_t)imagesize, false/*this is a FLOPPY image format*/, 1);
				}
				else {
					fseeko64(newDisk, 0L, SEEK_END);
					imagesize = ftello64(newDisk);
					sectors = imagesize / (uint64_t)sizes[0];
					setbuf(newDisk, NULL);
					newImage = new imageDisk(newDisk, fname, imagesize, (imagesize > 2880 * 1024) || assumeHardDisk);
				}
			}

			/* sometimes imageDisk is able to determine geometry automatically (HDI images) */
			if (newImage) {
				if (newImage->sectors != 0 && newImage->heads != 0 && newImage->cylinders != 0 && newImage->sector_size != 0) {
					/* prevent the code below from changing the geometry */
					sizes[0] = newImage->sector_size;
					sizes[1] = newImage->sectors;
					sizes[2] = newImage->heads;
					sizes[3] = newImage->cylinders;
				}
			}

			/* try auto-detect */
			if (sizes[3] == 0 && sizes[2] == 0) {
				DetectGeometry(newDisk, fname, sizes);
			}

			/* auto-fill: sector/track count */
			if (sizes[1] == 0) sizes[1] = 63;
			/* auto-fill: head/cylinder count */
			if (sizes[3]/*cylinders*/ == 0 && sizes[2]/*heads*/ == 0) {
				sizes[2] = 16; /* typical hard drive, unless a very old drive */
				sizes[3]/*cylinders*/ =
					(Bitu)(((uint64_t)sectors + ((uint64_t)sizes[2]/*heads*/ * (uint64_t)sizes[1]/*sectors/track*/) - (uint64_t)1u) /
					((uint64_t)sizes[2]/*heads*/ * (uint64_t)sizes[1]/*sectors/track*/));

				if (IS_PC98_ARCH) {
					/* TODO: PC-98 has its own issues with a 4096-cylinder limit */
				}
				else {
					/* INT 13h mapping, deal with 1024-cyl limit */
					while (sizes[3] > 1024) {
						if (sizes[2] >= 255) break; /* nothing more we can do */

						/* try to generate head count 16, 32, 64, 128, 255 */
						sizes[2]/*heads*/ *= 2;
						if (sizes[2] >= 256) sizes[2] = 255;

						/* and recompute cylinders */
						sizes[3]/*cylinders*/ =
							(Bitu)(((uint64_t)sectors + ((uint64_t)sizes[2]/*heads*/ * (uint64_t)sizes[1]/*sectors/track*/) - (uint64_t)1u) /
							((uint64_t)sizes[2]/*heads*/ * (uint64_t)sizes[1]/*sectors/track*/));
					}
				}
			}

			LOG(LOG_DOSMISC, LOG_NORMAL)("Mounting image as C/H/S %u/%u/%u with %u bytes/sector",
					(unsigned int)sizes[3], (unsigned int)sizes[2], (unsigned int)sizes[1], (unsigned int)sizes[0]);

			if (imagesize > 2880 * 1024) newImage->Set_Geometry((uint32_t)sizes[2], (uint32_t)sizes[3], (uint32_t)sizes[1], (uint32_t)sizes[0]);
			if (reserved_cylinders > 0) newImage->Set_Reserved_Cylinders((Bitu)reserved_cylinders);

			return newImage;
		}
};

void IMGMOUNT_ProgramStart(Program * * make) {
	*make=new IMGMOUNT;
}

void runImgmount(const char *str) {
	IMGMOUNT imgmount(Program::prg_nopsp);
	imgmount.cmd=new CommandLine("IMGMOUNT", str);
	imgmount.Run();
}

/* mount an ISO, calling directly into the IMGMOUNT program instead of roundabout through the command line parsing */
void runImgmountISO(const char drive,const std::vector<std::string> &paths,const bool replace) {
	IMGMOUNT imgmount(Program::prg_nopsp);
	imgmount.opt_replace = replace;
	imgmount.cmd=new CommandLine("IMGMOUNT", "");
	imgmount.MountIso(drive,paths,-1/*ide*/,-1/*ide*/);
}

void runImgmountISO(const std::string &device_spec,const std::string &device_spec_opts,const std::vector<std::string> &paths,const bool replace) {
	IMGMOUNT imgmount(Program::prg_nopsp);
	imgmount.opt_replace = replace;
	imgmount.cmd=new CommandLine("IMGMOUNT", "");
	imgmount.MountIsoToDeviceSpec(device_spec.c_str(),device_spec_opts.c_str(),paths);
}

Bitu DOS_SwitchKeyboardLayout(const char* new_layout, int32_t& tried_cp);
Bitu DOS_LoadKeyboardLayout(const char * layoutname, int32_t codepage, const char * codepagefile);
Bitu DOS_ChangeKeyboardLayout(const char* layoutname, int32_t codepage);
Bitu DOS_ChangeCodepage(int32_t codepage, const char* codepagefile);
const char* DOS_GetLoadedLayout(void);

#if !defined(OSFREE)
class KEYB : public Program {
public:
    void Run(void) override;
};

void KEYB::Run(void) {
    if (cmd->FindCommand(1,temp_line)) { /* first parameter is layout ID */
        if (cmd->FindString("?",temp_line,false)) {
            resetcolor = true;
            WriteOut(MSG_Get("PROGRAM_KEYB_SHOWHELP"));
        } else {
            Bitu keyb_error=0;  /* Return code of switching keyboard layouts */
            std::string cp_string="";
            const char* layout_id = temp_line.c_str();
            cmd->FindCommand(2,cp_string); /* second parameter is codepage number */
            int32_t cp = cp_string.size() ? atoi(cp_string.c_str()) : 0;;
            int32_t tocp = !strcasecmp(layout_id, "jp") ? 932 : (!strcasecmp(layout_id, "ko") ? 949 : (!strcasecmp(layout_id, "tw") || !strcasecmp(layout_id, "hk") || !strcasecmp(layout_id, "zht") || (!strcasecmp(layout_id, "zh") && ((cp == 950 || cp == 951) || (!cp_string.size() && (dos.loaded_codepage == 950 || dos.loaded_codepage == 951)))) ? (cp == 951 || (!cp_string.size() && dos.loaded_codepage == 951) ? 951 : 950) : (!strcasecmp(layout_id, "cn") || !strcasecmp(layout_id, "zhs") || !strcasecmp(layout_id, "zh") ? 936 : 0)));
            int32_t cpbak = dos.loaded_codepage;
            const char* layout_name = DOS_GetLoadedLayout();
            if(tocp && !IS_PC98_ARCH) {
                dos.loaded_codepage = tocp;
#if defined(USE_TTF)
                if(ttf.inUse) {
                    dos.loaded_codepage = cpbak;
                    toSetCodePage(NULL, tocp, -1);
                }
                else
#endif
                {
                    MSG_Init();
                    DOSBox_SetSysMenu();
                    if(isDBCSCP()) {
                        ShutFontHandle();
                        InitFontHandle();
                        JFONT_Init();
                    }
                    SetupDBCSTable();
                    runRescan("-A -Q");
#if C_OPENGL && DOSBOXMENU_TYPE == DOSBOXMENU_SDLDRAW
                    if(OpenGL_using() && control->opt_lang.size() && lastcp && lastcp != dos.loaded_codepage)
                        UpdateSDLDrawTexture();
#endif
                }
                if(!strcasecmp(layout_id, "jp")) {
                    keyb_error = DOS_LoadKeyboardLayout("jp", tocp, "auto"); /* Load a default layout if not loaded at all */
                    if(cp) keyb_error = DOS_ChangeCodepage(cp , "auto");
                    if(keyb_error == KEYB_NOERROR) DOS_ChangeKeyboardLayout("jp", cp ? cp : tocp);
                }
                else {
                    keyb_error = DOS_SwitchKeyboardLayout("us", tocp); /* set Korean and Chinese keyboard layout to be "us" */
                    /* FIX_ME: Chinese keyboards are identical to US keyboards, but some fixes may be needed for Korean unique keys */
                }
            }
            else if (cp) {
                char cp_file_name[256];
                if (cmd->FindCommand(3,cp_string)) {
                    /* third parameter is codepage file */
                    strcpy(cp_file_name, cp_string.c_str());
                } else {
                    /* no codepage file specified, use automatic selection */
                    strcpy(cp_file_name, "auto");
                }
                keyb_error = DOS_LoadKeyboardLayout(layout_id, cp, cp_file_name);
            }
            else {
                if(!strcasecmp(layout_id, "us")) {
                    keyb_error = DOS_LoadKeyboardLayout("us", 437, "auto"); /* set 437 as default codepage for US layout */
                    dos.loaded_codepage = 437;
                }
                else {
                    if(layout_name == NULL) {
                        keyb_error = DOS_LoadKeyboardLayout("us", 437, "auto"); /* Load a default layout if not loaded at all */
                    }
                    keyb_error = DOS_SwitchKeyboardLayout(layout_id, cp);
                }
            }
            switch (keyb_error) {
                case KEYB_NOERROR:
                {
                    SwitchLanguage(cpbak, cp ? cp : tocp, true);
                    WriteOut(MSG_Get("PROGRAM_KEYB_NOERROR"),layout_id, dos.loaded_codepage);
                    runRescan("-A -Q");
#if C_OPENGL && DOSBOXMENU_TYPE == DOSBOXMENU_SDLDRAW
                    if (OpenGL_using() && control->opt_lang.size() && lastcp && lastcp != dos.loaded_codepage)
                        UpdateSDLDrawTexture();
#endif
                    break;
                }
                case KEYB_FILENOTFOUND:
                    if (temp_line!="/?"&&temp_line!="-?") WriteOut(MSG_Get("PROGRAM_KEYB_FILENOTFOUND"),layout_id);
                    WriteOut(MSG_Get("PROGRAM_KEYB_SHOWHELP"));
                    break;
                case KEYB_INVALIDFILE:
                    WriteOut(MSG_Get("PROGRAM_KEYB_INVALIDFILE"),layout_id);
                    break;
                case KEYB_LAYOUTNOTFOUND:
                    WriteOut(MSG_Get("PROGRAM_KEYB_LAYOUTNOTFOUND"),layout_id, cp ? cp : tocp);
                    break;
                case KEYB_INVALIDCPFILE:
                    WriteOut(MSG_Get("PROGRAM_KEYB_INVCPFILE"),layout_id);
                    WriteOut(MSG_Get("PROGRAM_KEYB_SHOWHELP"));
                    break;
                case KEYB_LOADERROR:
                    WriteOut("Layout load error\n");
                    break;
                default:
                    LOG(LOG_DOSMISC,LOG_ERROR)("KEYB:Invalid returncode %x",(int)keyb_error);
                    break;
            }
        }
    } else {
        /* no parameter in the command line, just output codepage info and possibly loaded layout ID */
        const char* layout_name = DOS_GetLoadedLayout();
        if (layout_name==NULL) {
            WriteOut(MSG_Get("PROGRAM_KEYB_INFO"),dos.loaded_codepage);
        } else {
            WriteOut(MSG_Get("PROGRAM_KEYB_INFO_LAYOUT"),dos.loaded_codepage,layout_name);
        }
    }
}

static void KEYB_ProgramStart(Program * * make) {
    *make=new KEYB;
}
#endif

// MODE

#if !defined(OSFREE)
class MODE : public Program {
public:
    void Run(void) override;
private:
	void PrintStatus() {
        WriteOut(MSG_Get("PROGRAM_MODE_STATUS"), COLS, LINES);
#if defined(USE_TTF)
        if(!ttf.inUse)
#endif
            WriteOut(MSG_Get("PROGRAM_MODE_NOTSUPPORTED"));
	}
    int LINES = 25, COLS = 80;
};

bool setlines(const char *mname);
void MODE::Run(void) {
    uint16_t rate=0,delay=0,cols=0,lines=0,mode;
    LINES=(IS_EGAVGA_ARCH?real_readb(BIOSMEM_SEG,BIOSMEM_NB_ROWS):24)+1;
    COLS=real_readw(BIOSMEM_SEG,BIOSMEM_NB_COLS);
    if (!cmd->FindCommand(1,temp_line)) {
        PrintStatus();
        return;
    }
    if (temp_line=="-?" || temp_line=="/?") {
        WriteOut(MSG_Get("PROGRAM_MODE_USAGE"));
        return;
    }
    else if (strcasecmp(temp_line.c_str(),"con")==0 || strcasecmp(temp_line.c_str(),"con:")==0) {
        if (IS_PC98_ARCH) return;
        if (cmd->GetCount()<2) {
            PrintStatus();
            return;
        }
        if (cmd->FindStringBegin("rate=", temp_line,false)) rate=atoi(temp_line.c_str());
        if (cmd->FindStringBegin("delay=", temp_line,false)) delay=atoi(temp_line.c_str());
        if (cmd->FindStringBegin("cols=", temp_line,false)) cols=atoi(temp_line.c_str()); else cols=COLS;
        if (cmd->FindStringBegin("lines=",temp_line,false)) lines=atoi(temp_line.c_str()); else lines=LINES;
        bool optr=cmd->FindStringBegin("rate=", temp_line,true), optd=cmd->FindStringBegin("delay=",temp_line,true), optc=cmd->FindStringBegin("cols=", temp_line,true), optl=cmd->FindStringBegin("lines=",temp_line,true);
        if ((optr&&!optd)||(optd&&!optr)) {
            WriteOut(MSG_Get("PROGRAM_MODE_RATE_DELAY"));
            return;
        }
        if (cmd->GetCount()>1) goto modeparam;
        if (optr&&optd) {
            if (rate<1 || rate>32 || delay<1 || delay>4) goto modeparam;
            IO_Write(0x60,0xf3); IO_Write(0x60,(uint8_t)(((delay-1)<<5)|(32-rate)));
        }
        if ((optc||optl)&&(cols!=COLS||lines!=LINES)) {
            std::string cmd="line_"+std::to_string((int)cols)+"x"+std::to_string((int)lines);
            if (!setlines(cmd.c_str())) goto modeparam;
        }
        return;
    }
    else if (cmd->GetCount()>1) goto modeparam;
    else if (strcasecmp(temp_line.c_str(),"mono")==0) mode=7;
    else if (machine==MCH_HERC || machine==MCH_MDA) goto modeparam;
    else if (strcasecmp(temp_line.c_str(),"co80")==0) mode=3;
    else if (strcasecmp(temp_line.c_str(),"bw80")==0) mode=2;
    else if (strcasecmp(temp_line.c_str(),"co40")==0) mode=1;
    else if (strcasecmp(temp_line.c_str(),"bw40")==0) mode=0;
    else goto modeparam;
    mem_writeb(BIOS_CONFIGURATION,(mem_readb(BIOS_CONFIGURATION)&0xcf)|((mode==7)?0x30:0x20));
    reg_ax=mode;
    CALLBACK_RunRealInt(0x10);
    return;
modeparam:
    WriteOut(MSG_Get("PROGRAM_MODE_INVALID_PARAMETERS"));
    return;
}

static void MODE_ProgramStart(Program * * make) {
    *make=new MODE;
}
#endif
/*
// MORE
class MORE : public Program {
public:
    void Run(void);
};

void MORE::Run(void) {
    if (cmd->GetCount()) {
        WriteOut(MSG_Get("PROGRAM_MORE_USAGE"));
        return;
    }
    uint16_t ncols=mem_readw(BIOS_SCREEN_COLUMNS);
    uint16_t nrows=(uint16_t)mem_readb(BIOS_ROWS_ON_SCREEN_MINUS_1);
    uint16_t col=1,row=1;
    uint8_t c;uint16_t n=1;
    WriteOut("\n");
    while (n) {
        DOS_ReadFile(STDIN,&c,&n);
        if (n==0 || c==0x1a) break; // stop at EOF
        switch (c) {
            case 0x07: break;
            case 0x08: if (col>1) col--; break;
            case 0x09: col=((col+7)&~7)+1; break;
            case 0x0a: row++; break;
            case 0x0d: col=1; break;
            default: col++; break;
        }
        if (col>ncols) {col=1;row++;}
        DOS_WriteFile(STDOUT,&c,&n);
        if (row>=nrows) {
            WriteOut(MSG_Get("PROGRAM_MORE_MORE"));
            DOS_ReadFile(STDERR,&c,&n);
            if (c==0) DOS_ReadFile(STDERR,&c,&n); // read extended key
            WriteOut("\n\n");
            col=row=1;
        }
    }
}

static void MORE_ProgramStart(Program * * make) {
    *make=new MORE;
}
*/

void MIXER_ProgramStart(Program * * make);
void REDOS_ProgramStart(Program * * make);
void SHELL_ProgramStart(Program * * make);
void SERIAL_ProgramStart(Program * * make);
#if !defined(OSFREE)
void CONFIG_ProgramStart(Program * * make);
#endif
void IPXNET_ProgramStart(Program * * make);
#if (defined(C_SDL_NET) || defined(C_SDL2_NET))
void ETHNET_ProgramStart(Program * * make);
void NETBIND_ProgramStart(Program * * make);
bool NDIS_IsActive(void);
#endif
void A20GATE_ProgramStart(Program * * make);
void CGASNOW_ProgramStart(Program * * make);
void PARALLEL_ProgramStart(Program * * make);
void PC98UTIL_ProgramStart(Program * * make);

bool PC98_N88BASIC_RunUnderDOS(uint16_t block,uint16_t paras,const std::string &program);

/* DBXBASIC: the N88-BASIC(86) emulation as a DOS program (PC-98 mode only) */
class DBXBASIC : public Program {
public:
    void Run(void) override {
        if (cmd->FindExist("/?",false) || cmd->FindExist("-?",false)) {
            WriteOut("Starts the emulated N88-BASIC(86) interpreter (PC-98 ROM BASIC).\n\n"
                     "DBXBASIC [file]\n\n"
                     "  file  an ASCII BASIC program to load and run\n\n"
                     "Type SYSTEM to return to DOS.\n");
            return;
        }
        std::string program;
        std::string fname;
        if (cmd->FindCommand(1,fname)) {
            uint16_t handle;
            if (!DOS_OpenFile(fname.c_str(),OPEN_READ,&handle)) {
                WriteOut("File not found: %s\n",fname.c_str());
                return;
            }
            uint8_t buf[512];
            for (;;) {
                uint16_t n = sizeof(buf);
                if (!DOS_ReadFile(handle,buf,&n) || n == 0) break;
                program.append((const char *)buf,n);
                if (program.size() > 0x10000) break;
            }
            DOS_CloseFile(handle);
        }
        if (!IS_PC98_ARCH) {
            WriteOut("DBXBASIC needs PC-98 mode.\n");
            return;
        }
        /* data segment (64KB), variable segment, array area */
        uint16_t blocks = 0xFFFF,seg = 0;
        DOS_AllocateMemory(&seg,&blocks);	/* fails, returns the largest free block */
        if (blocks < 0x2400) {
            WriteOut("Not enough memory for DBXBASIC.\n");
            return;
        }
        if (blocks > 0x6000) blocks = 0x6000;
        if (!DOS_AllocateMemory(&seg,&blocks)) {
            WriteOut("Not enough memory for DBXBASIC.\n");
            return;
        }
        PC98_N88BASIC_RunUnderDOS(seg,blocks,program);
        DOS_FreeMemory(seg);
    }
};

static void DBXBASIC_ProgramStart(Program * * make) {
    *make = new DBXBASIC;
}
void VESAMOED_ProgramStart(Program * * make);
void VFRCRATE_ProgramStart(Program * * make);

#if defined C_DEBUG
# if !defined(OSFREE)
class NMITEST : public Program {
public:
    void Run(void) override {
        if (cmd->FindExist("-?", false) || cmd->FindExist("/?", false)) {
			WriteOut(MSG_Get("PROGRAM_NMITEST_HELP"));
            return;
		}
        WriteOut(MSG_Get("PROGRAM_NMITEST_GENERATE_NMI"));
        CPU_Raise_NMI();
    }
};

static void NMITEST_ProgramStart(Program * * make) {
    *make=new NMITEST;
}
# endif
#endif

#if !defined(OSFREE)
class CAPMOUSE : public Program
{
public:
	void Run() override
    {
        auto val = 0;
        auto tmp = std::string("");

        if(cmd->GetCount() == 0)
            val = -1;
        else if(cmd->FindExist("/?", true))
            val = 0;
        else if(cmd->FindExist("/C", false))
            val = 1;
        else if(cmd->FindExist("/R", false))
            val = 2;

        auto cap = false;
        switch(val)
        {
        case -1:
        case 2:
            break;
        case 1:
            cap = true;
            break;
        case 0:
        default:
            WriteOut(MSG_Get("PROGRAM_CAPMOUSE_HELP"));
            return;
        }

        if (val>-1) {
            CaptureMouseNotify(!cap);
            GFX_CaptureMouse(cap);
        }
        std::string msg;
        msg.append(MSG_Get("PROGRAM_CAPMOUSE_MOUSE"));
        if (val==-1) msg.append(MSG_Get("PROGRAM_CAPMOUSE_CURRENTLY"));
        msg.append(Mouse_IsLocked() ? MSG_Get("PROGRAM_CAPMOUSE_CAPTURED") : MSG_Get("PROGRAM_CAPMOUSE_RELEASED"));
        msg.append(".\n");
        WriteOut(msg.c_str());
    }
};

void CAPMOUSE_ProgramStart(Program** make)
{
	*make = new CAPMOUSE;
}
#endif

#if !defined(OSFREE)
class LABEL : public Program
{
	public:
		void Help() {
			WriteOut(MSG_Get("PROGRAM_LABEL_HELP"));
		}
		void Run() override
		{
			/* MS-DOS behavior: If no label provided at the command line, prompt for one.
			 *
			 * LABEL [drive:] [label]
			 *
			 * No options are supported in MS-DOS, and the label can have spaces in it.
			 * This is valid, apparently:
			 *
			 * LABEL H E L L O
			 *
			 * Will set the volume label to "H E L L O"
			 *
			 * Label /? will print help.
			 */
			std::string label;
			uint8_t drive = DOS_GetDefaultDrive();
			const char *raw = cmd->GetRawCmdline().c_str();

			/* skip space */
			while (*raw == ' ') raw++;

			/* options */
			if (raw[0] == '/') {
				raw++;
				if (raw[0] == '?') {
					Help();
					return;
				}
			}

			/* is the next part a drive letter? */
			if (raw[0] != 0 && raw[1] != 0) {
				if (isalpha(raw[0]) && raw[1] == ':') {
					drive = tolower(raw[0]) - 'a';
					raw += 2;
					while (*raw == ' ') raw++;
				}
			}

			if (drive >= DOS_DRIVES || !Drives[drive]) {
				WriteOut(MSG_Get("SHELL_ILLEGAL_DRIVE"));
				return;
			}

			/* then the label. MS-DOS behavior is to treat the rest of the command line, spaces and all, as the label */
			if (*raw != 0) {
				label = raw;
			}

			/* if the label is longer than 11 chars or contains a dot, MS-DOS will reject it and then prompt for another label */
			if (label.length() > 11) {
				WriteOut(MSG_Get("PROGRAM_LABEL_TOOLONG"));
				label.clear();
			}
			else if (label.find_first_of(".:/\\") != std::string::npos) {
				WriteOut(MSG_Get("PROGRAM_LABEL_BADCHARS"));
				label.clear();
			}

			/* if no label provided, MS-DOS will display the current label and serial number and prompt the user to type in a new label. */
			if (label.empty()) {
				std::string clabel = Drives[drive]->GetLabel();

				if (!clabel.empty())
					WriteOut(MSG_Get("PROGRAM_LABEL_VOLUMEIS"),drive+'A',clabel.c_str());
				else
					WriteOut(MSG_Get("PROGRAM_LABEL_NOLABEL"),drive+'A');
			}

			/* If no label is provided, MS-DOS will prompt the user whether to delete the label. */
			if (label.empty()) {
				uint8_t c,ans=0;
				uint16_t s;

				/* It does not make sense to say drive C: has no label, then prompt to delete it */
				if ((*Drives[drive]->GetLabel()) == 0) return;

				inshell = true;
				do {
					WriteOut(MSG_Get("PROGRAM_LABEL_DELETE"));
					s = 1;
					DOS_ReadFile(STDIN,&c,&s);
					WriteOut("\n");
					if (s != 1 || c == 3) {inshell=false;return;}
					ans = uint8_t(tolower(char(c)));
				} while (!(ans == char_yes || ans == char_no));
				inshell = false;

				if (ans != char_yes) return;
			}

			/* delete then create the label */
			Drives[drive]->SetLabel("",false,true);
			Drives[drive]->SetLabel(label.c_str(),false,true);
		}
};

void LABEL_ProgramStart(Program** make)
{
	*make = new LABEL;
}
#endif

std::vector<std::string> MAPPER_GetEventNames(const std::string &prefix);
void MAPPER_AutoType(std::vector<std::string> &sequence, const uint32_t wait_ms, const uint32_t pacing_ms, bool choice);

#if !defined(OSFREE)
class AUTOTYPE : public Program {
public:
	void Run() override;

private:
	void PrintUsage();
	void PrintKeys();
	bool ReadDoubleArg(const std::string &name,
	                   const char *flag,
	                   const double &def_value,
	                   const double &min_value,
	                   const double &max_value,
	                   double &value);
};

void AUTOTYPE_ProgramStart(Program **make);

void AUTOTYPE::PrintUsage()
{
	resetcolor = true;
	WriteOut(MSG_Get("PROGRAM_AUTOTYPE_HELP"));
}

// Prints the key-names for the mapper's currently-bound events.
void AUTOTYPE::PrintKeys()
{
	const std::vector<std::string> names = MAPPER_GetEventNames("key_");

	// Keep track of the longest key name
	size_t max_length = 0;
	for (const auto &name : names)
		max_length = (std::max)(name.length(), max_length);

	// Sanity check to avoid dividing by 0
	if (!max_length) {
		WriteOut_NoParsing(MSG_Get("PROGRAM_AUTOTYPE_NO_BINDINGS"));
		return;
	}

	// Setup our rows and columns
	const size_t wrap_width = 72; // comfortable columns not pushed to the edge
	const size_t columns = wrap_width / max_length;
	const size_t rows = ceil_udivide(names.size(), columns);

	// Build the string output by rows and columns
	auto name = names.begin();
	for (size_t row = 0; row < rows; ++row) {
		for (size_t i = row; i < names.size(); i += rows)
			WriteOut("  %-*s", static_cast<int>(max_length), (name[i].size()==1&&name[i][0]>='a'&&name[i][0]<='z'?name[i]+" ("+std::string(1, toupper(name[i][0]))+")":name[i]).c_str());
		WriteOut_NoParsing("\n");
	}
}

/*
 *  Converts a string to a finite number (such as float or double).
 *  Returns the number or quiet_NaN, if it could not be parsed.
 *  This function does not attempt to capture exceptions that may
 *  be thrown from std::stod(...)
 */
template<typename T>
T to_finite(const std::string& input) {
	// Defensively set NaN from the get-go
	T result = std::numeric_limits<T>::quiet_NaN();
	size_t bytes_read = 0;
	try {
		const double interim = std::stod(input, &bytes_read);
		if (!input.empty() && bytes_read == input.size())
			result = static_cast<T>(interim);
	}
	// Capture expected exceptions stod may throw
    catch (std::invalid_argument& e) { (void)e;  }
    catch (std::out_of_range& e) { (void)e; }
	return result;
}

/*
 *  Reads a floating point argument from command line, where:
 *  - name is a human description for the flag, ie: DELAY
 *  - flag is the command-line flag, ie: -d or -delay
 *  - default is the default value if the flag doesn't exist
 *  - value will be populated with the default or provided value
 *
 *  Returns:
 *    true if 'value' is set to the default or read from the arg.
 *    false if the argument was used but could not be parsed.
 */
bool AUTOTYPE::ReadDoubleArg(const std::string &name,
                             const char *flag,
                             const double &def_value,
                             const double &min_value,
                             const double &max_value,
                             double &value)
{
	bool result = false;
	std::string str_value;

	// Is the user trying to set this flag?
	if (cmd->FindString(flag, str_value, true)) {
		// Can the user's value be parsed?
		const double user_value = to_finite<double>(str_value);
		if (isfinite(user_value)) {
			result = true;

			// Clamp the user's value if needed
			value = clamp(user_value, min_value, max_value);

			// Inform them if we had to clamp their value
			if (fabs(user_value - value) >
			    std::numeric_limits<double>::epsilon())
				WriteOut(MSG_Get("PROGRAM_AUTOTYPE_CLAMP_VALUE"), name.c_str(), user_value, value);
		} else { // Otherwise we couldn't parse their value
			WriteOut(MSG_Get("PROGRAM_AUTOTYPE_INVALID_VALUE"), name.c_str(), str_value.c_str());
		}
	} else { // Otherwise they haven't passed this flag
		value = def_value;
		result = true;
	}
	return result;
}

void AUTOTYPE::Run()
{
	// Hack To allow long commandlines
	ChangeToLongCmd();

	// Usage
	if (!cmd->GetCount()||(cmd->GetCount()==1 && (cmd->FindExist("-?", false) || cmd->FindExist("/?", false)))) {
		PrintUsage();
		return;
	}

	// Print available keys
	if (cmd->FindExist("-list", false) || cmd->FindExist("/list", false)) {
		PrintKeys();
		return;
	}

	// Get the wait delay in milliseconds
	double wait_s;
	constexpr double def_wait_s = 2.0;
	constexpr double min_wait_s = 0.0;
	constexpr double max_wait_s = 30.0;
	if (!ReadDoubleArg("WAIT", "-w", def_wait_s, min_wait_s, max_wait_s, wait_s))
		return;
	const auto wait_ms = static_cast<uint32_t>(wait_s * 1000);

	// Get the inter-key pacing in milliseconds
	double pace_s;
	constexpr double def_pace_s = 0.5;
	constexpr double min_pace_s = 0.0;
	constexpr double max_pace_s = 10.0;
	if (!ReadDoubleArg("PACE", "-p", def_pace_s, min_pace_s, max_pace_s, pace_s))
		return;
	const auto pace_ms = static_cast<uint32_t>(pace_s * 1000);

	// Get the button sequence
	std::vector<std::string> sequence;
	cmd->FillVector(sequence);
	if (sequence.empty()) {
		WriteOut_NoParsing("AUTOTYPE: button sequence is empty\n");
		return;
	}
	MAPPER_AutoType(sequence, wait_ms, pace_ms, false);
}

void AUTOTYPE_ProgramStart(Program **make)
{
	*make = new AUTOTYPE;
}
#endif

#if !defined(OSFREE)
class ADDKEY : public Program {
public:
    void Run(void) override;
private:
	void PrintUsage() {
        WriteOut(MSG_Get("PROGRAM_ADDKEY_HELP"));
	}
};

void ADDKEY::Run()
{
	// Hack To allow long commandlines
	ChangeToLongCmd();

	// Usage
	if (cmd->FindExist("-?", false) || cmd->FindExist("/?", false)) {
		PrintUsage();
		return;
	}
	char *args=(char *)cmd->GetRawCmdline().c_str();
	args=trim(args);
	DOS_Shell temp;
	temp.CMD_ADDKEY(args);
}

static void ADDKEY_ProgramStart(Program * * make) {
    *make=new ADDKEY;
}
#endif

#if !defined(OSFREE)
class LS : public Program {
public:
    void Run(void) override;
};

void LS::Run()
{
	std::string tmp = "";
	cmd->GetStringRemain(tmp);
	char args[CMD_MAXLINE];
	strcpy(args, tmp.c_str());
	DOS_Shell temp;
	temp.CMD_LS(args);
}

static void LS_ProgramStart(Program * * make) {
    *make=new LS;
}
#endif

#if !defined(OSFREE)
class CHOICE : public Program {
public:
    void Run(void) override;
};

void CHOICE::Run()
{
	std::string tmp = "";
	cmd->GetStringRemain(tmp);
	char args[CMD_MAXLINE];
	strcpy(args, tmp.c_str());
	DOS_Shell temp;
	temp.CMD_CHOICE(args);
	result_errorcode = dos.return_code;
}

void CHOICE_ProgramStart(Program **make)
{
	*make = new CHOICE;
}
#endif

#if !defined(OSFREE)
class COUNTRY : public Program {
public:
    void Run(void) override;
};

void COUNTRY::Run()
{
	char *args=(char *)cmd->GetRawCmdline().c_str();
	args=trim(args);
	DOS_Shell temp;
	temp.CMD_COUNTRY(args);
}

static void COUNTRY_ProgramStart(Program * * make) {
    *make=new COUNTRY;
}
#endif

#ifdef C_ICONV
# if !defined(OSFREE)
class UTF8 : public Program {
public:
    void Run(void) override;
private:
	void PrintUsage() {
        WriteOut(MSG_Get("PROGRAM_UTF8_HELP"));
	}
};

void UTF8::Run()
{
	if (cmd->FindExist("-?", false) || cmd->FindExist("/?", false)) {
		PrintUsage();
		return;
	}
    if (usecon) {
        WriteOut(MSG_Get("PROGRAM_UTF8_NO_TEXT"));
        return;
    }
    // int cp=dos.loaded_codepage; /* unused */
    char target[11] = "CP437";
    if (dos.loaded_codepage==808) strcpy(target, "CP866");
    else if (dos.loaded_codepage==859) strcpy(target, "CP858");
    else if (dos.loaded_codepage==867) strcpy(target, "CP862");
    else if (dos.loaded_codepage==872) strcpy(target, "CP855");
    else if (dos.loaded_codepage==951 && !uao) strcpy(target, "BIG5HKSCS");
    else if (dos.loaded_codepage==951) strcpy(target, "CP950");
    else if (!(customcp && dos.loaded_codepage==customcp) && !(altcp && dos.loaded_codepage==altcp)) sprintf(target, "CP%d", dos.loaded_codepage);
    _Iconv<char,test_char_t> *x = _Iconv<char,test_char_t>::create("UTF-8");
    _Iconv<test_char_t,char> *fx = _Iconv<test_char_t,char>::create(target);
    if (x == NULL || fx == NULL) {
        WriteOut(MSG_Get("PROGRAM_UTF8_INVALIDCP"));
        return;
    }
    test_string dst;
    std::string text="";
    char temp[4096];
    morelen=true;
    bool first=true;
    uint8_t c;uint16_t m=1;
    while (true) {
        DOS_ReadFile (STDIN,&c,&m);
        if (m) text+=std::string(1, c);
        if (m && first && text.size() == 2 && (((uint8_t)text[0] == 0xFE && (uint8_t)text[1] == 0xFF) || ((uint8_t)text[0] == 0xFF && (uint8_t)text[1] == 0xFE))) {
            WriteOut(MSG_Get("PROGRAM_UTF8_NOT_UTF8"));
            break;
        }
        if (m && first && text.size() == 3 && (uint8_t)text[0] == 0xEF && (uint8_t)text[1] == 0xBB && (uint8_t)text[2] == 0xBF) {
            first=false;
            text="";
        } else if (!m || c==0x1A || c==0xA || (text.size()>1 && (uint8_t)text[text.size()-2] == 0xD)) {
            if (c!=0xA && text.size()>1 && (uint8_t)text[text.size()-2] == 0xD) text[text.size()-1] = 0xA;
            if (CodePageHostToGuestUTF8(temp,text.c_str())) {
                WriteOut_NoParsing(temp, true);
            } else {
                x->set_src(text.c_str());
                if ((customcp && dos.loaded_codepage==customcp) || (altcp && dos.loaded_codepage==altcp) || x->string_convert_dest(dst) < 0 || (text.size() && !fx->string_convert(dst).size())) {
                    WriteOut(MSG_Get("PROGRAM_UTF8_CONVERSION_ERROR"));
                    morelen=false;
                    return;
                } else
                    WriteOut_NoParsing(fx->string_convert(dst).c_str(), true);
            }
            first=false;
            text="";
            if (!m||c==0x1A) break;
            else if (c!=0xA) text+=std::string(1, c);
        }
    }
    x->finish();
    morelen=false;
}

static void UTF8_ProgramStart(Program * * make) {
    *make=new UTF8;
}
# endif

# if !defined(OSFREE)
class UTF16 : public Program {
public:
    void Run(void) override;
private:
	void PrintUsage() {
        WriteOut(MSG_Get("PROGRAM_UTF16_HELP"));
	}
};

void UTF16::Run()
{
	if (cmd->FindExist("-?", false) || cmd->FindExist("/?", false)) {
		PrintUsage();
		return;
	}
    if (usecon) {
        WriteOut(MSG_Get("PROGRAM_UTF8_NO_TEXT"));
        return;
    }
    char target[11] = "CP437";
    if (dos.loaded_codepage==808) strcpy(target, "CP866");
    else if (dos.loaded_codepage==859) strcpy(target, "CP858");
    else if (dos.loaded_codepage==867) strcpy(target, "CP862");
    else if (dos.loaded_codepage==872) strcpy(target, "CP855");
    else if (dos.loaded_codepage==951 && !uao) strcpy(target, "BIG5HKSCS");
    else if (dos.loaded_codepage==951) strcpy(target, "CP950");
    else if (!(customcp && dos.loaded_codepage==customcp) && !(altcp && dos.loaded_codepage==altcp)) sprintf(target, "CP%d", dos.loaded_codepage);
    uint8_t buf[3];uint16_t m=2;
    DOS_ReadFile (STDIN,buf,&m);
    if (m<2) {
        if (m==1) WriteOut(MSG_Get("PROGRAM_UTF8_CONVERSION_ERROR"));
        return;
    }
    bool le=true;
	if (cmd->FindExist("-BE", false) || cmd->FindExist("/BE", false))
		le=false;
	else if (cmd->FindExist("-LE", false) || cmd->FindExist("/LE", false))
		le=true;
    else if (buf[0] == 0xFE && buf[1]== 0xFF)
        le=false;
    else if (buf[0] == 0xFF && buf[1]== 0xFE)
        le=true;
#if defined(MACOSX)
    else
        le=false;
#endif
    _Iconv<test_char_t,char> *x = _Iconv<test_char_t,char>::create(target);
    if (x == NULL) {
        WriteOut(MSG_Get("PROGRAM_UTF8_INVALIDCP"));
        return;
    }
    test_char dst;
    test_char_t *wch;
    test_char_t ch = 0;
    std::wstring text=L"";
    char temp[4096];
    unsigned int c=0;
    morelen=true;
    bool first=true;
    while (true) {
        if (!first || (buf[0] == 0xFE && buf[1]== 0xFF) || (buf[0] == 0xFF && buf[1]== 0xFE)) DOS_ReadFile (STDIN,buf,&m);
        first=false;
        if (m==1) {
            WriteOut(MSG_Get("PROGRAM_UTF8_CONVERSION_ERROR"));
            break;
        } else if (m==2) {
            ch=buf[le?1:0]*0x100+buf[le?0:1];
            text+=ch;
            c++;
        }
        if (!m || ch==0x1A || ch==0xA || (c>1 && text[c-2] == 0xD)) {
            if (ch!=0xA && c>1 && text[c-2] == 0xD) {text[c-1] = 0xA;}
            wch=new test_char_t[c+1];
            for (unsigned int i=0; i<c; i++) wch[i]=(test_char_t)text[i];
            wch[c]=0;
            if (CodePageHostToGuestUTF16(temp,wch)) {
                WriteOut_NoParsing(temp, true);
            } else {
                x->set_src(wch);
                if ((customcp && dos.loaded_codepage==customcp) || (altcp && dos.loaded_codepage==altcp) || x->string_convert_dest(dst) < 0 || (c && !dst.size())) {
                    WriteOut(MSG_Get("PROGRAM_UTF8_CONVERSION_ERROR"));
                    delete[] wch;
                    morelen=false;
                    return;
                } else
                    WriteOut_NoParsing(dst.c_str(), true);
            }
            delete[] wch;
            text=L"";
            c=0;
            if (!m||ch==0x1A) break;
            else if (ch!=0xA) {text+=ch;c++;}
        }
    }
    x->finish();
    morelen=false;
}

static void UTF16_ProgramStart(Program * * make) {
    *make=new UTF16;
}
# endif
#endif

#if !defined(OSFREE)
class VTEXT : public Program {
public:
    void Run(void) override;
private:
	void PrintUsage() {
        WriteOut(MSG_Get("PROGRAM_VTEXT_HELP"));
	}
};

void VTEXT::Run()
{
	if (cmd->FindExist("-?", false) || cmd->FindExist("/?", false)) {
		PrintUsage();
		return;
	}
	std::string tmp = "";
	cmd->GetStringRemain(tmp);
	char args[CMD_MAXLINE];
	strcpy(args, tmp.c_str());
	DOS_Shell temp;
	temp.CMD_VTEXT(args);
}

static void VTEXT_ProgramStart(Program * * make) {
    *make=new VTEXT;
}
#endif

#if !defined(OSFREE)
class DCGA : public Program {
public:
    void Run(void) override;
};

void DCGA::Run()
{
    uint16_t oldax=reg_ax;
    reg_ax = 0x74;
    CALLBACK_RunRealInt(0x10);
    reg_ax = oldax;
}

static void DCGA_ProgramStart(Program * * make) {
    *make=new DCGA;
}
#endif

#if !defined(OSFREE)
class TEXT80X25 : public Program {
public:
    void Run(void) override;
};

void TEXT80X25::Run()
{
	if (cmd->FindExist("-?", false) || cmd->FindExist("/?", false)) {
		 WriteOut(MSG_Get("PROGRAM_SET80x25"));
		return;
	}
    clear_screen();
    setlines("line_80x25");
    show_prompt();
}

static void TEXT80X25_ProgramStart(Program * * make) {
    *make=new TEXT80X25;
}
#endif

#if !defined(OSFREE)
class TEXT80X43 : public Program {
public:
    void Run(void) override;
};

void TEXT80X43::Run()
{
	if (cmd->FindExist("-?", false) || cmd->FindExist("/?", false)) {
        WriteOut(MSG_Get("PROGRAM_SET80x43"));
		return;
	}
    clear_screen();
    setlines("line_80x43");
    show_prompt();
}

static void TEXT80X43_ProgramStart(Program * * make) {
    *make=new TEXT80X43;
}
#endif

#if !defined(OSFREE)
class TEXT80X50 : public Program {
public:
    void Run(void) override;
};

void TEXT80X50::Run()
{
	if (cmd->FindExist("-?", false) || cmd->FindExist("/?", false)) {
        WriteOut(MSG_Get("PROGRAM_SET80x50"));
		return;
	}
    clear_screen();
    setlines("line_80x50");
    show_prompt();
}

static void TEXT80X50_ProgramStart(Program * * make) {
    *make=new TEXT80X50;
}
#endif

#if !defined(OSFREE)
class TEXT80X60 : public Program {
public:
    void Run(void) override;
};

void TEXT80X60::Run()
{
	if (cmd->FindExist("-?", false) || cmd->FindExist("/?", false)) {
        WriteOut(MSG_Get("PROGRAM_SET80x60"));
		return;
	}
    clear_screen();
    setlines("line_80x60");
    show_prompt();
}

static void TEXT80X60_ProgramStart(Program * * make) {
    *make=new TEXT80X60;
}
#endif

#if !defined(OSFREE)
class TEXT132X25 : public Program {
public:
    void Run(void) override;
};

void TEXT132X25::Run()
{
	if (cmd->FindExist("-?", false) || cmd->FindExist("/?", false)) {
        WriteOut(MSG_Get("PROGRAM_SET132x25"));
		return;
	}
    clear_screen();
    setlines("line_132x25");
    show_prompt();
}

static void TEXT132X25_ProgramStart(Program * * make) {
    *make=new TEXT132X25;
}
#endif

#if !defined(OSFREE)
class TEXT132X43 : public Program {
public:
    void Run(void) override;
};

void TEXT132X43::Run()
{
	if (cmd->FindExist("-?", false) || cmd->FindExist("/?", false)) {
        WriteOut(MSG_Get("PROGRAM_SET132x43"));
		return;
	}
    clear_screen();
    setlines("line_132x43");
    show_prompt();
}

static void TEXT132X43_ProgramStart(Program * * make) {
    *make=new TEXT132X43;
}
#endif

#if !defined(OSFREE)
class TEXT132X50 : public Program {
public:
    void Run(void) override;
};

void TEXT132X50::Run()
{
	if (cmd->FindExist("-?", false) || cmd->FindExist("/?", false)) {
        WriteOut(MSG_Get("PROGRAM_SET132x50"));
        return;
	}
    clear_screen();
    setlines("line_132x50");
    show_prompt();
}

static void TEXT132X50_ProgramStart(Program * * make) {
    *make=new TEXT132X50;
}
#endif

#if !defined(OSFREE)
class TEXT132X60 : public Program {
public:
    void Run(void) override;
};

void TEXT132X60::Run()
{
	if (cmd->FindExist("-?", false) || cmd->FindExist("/?", false)) {
        WriteOut(MSG_Get("PROGRAM_SET132x60"));
        return;
	}
    clear_screen();
    setlines("line_132x60");
    show_prompt();
}

static void TEXT132X60_ProgramStart(Program * * make) {
    *make=new TEXT132X60;
}
#endif

#if !defined(OSFREE)
class HELP : public Program {
public:
    void Run(void) override;
};

void HELP::Run()
{
	std::string tmp = "";
	cmd->GetStringRemain(tmp);
	char args[CMD_MAXLINE];
	strcpy(args, tmp.c_str());
	DOS_Shell temp;
	temp.CMD_HELP(args);
}

static void HELP_ProgramStart(Program * * make) {
    *make=new HELP;
}
#endif

#if !defined(OSFREE)
class DELTREE : public Program {
public:
    void Run(void) override;
private:
	void PrintUsage() {
        WriteOut(MSG_Get("PROGRAM_DELTREE_HELP"));
	}
};

void DELTREE::Run()
{
	// Hack To allow long commandlines
	ChangeToLongCmd();

	// Usage
	if (cmd->FindExist("-?", false) || cmd->FindExist("/?", false)) {
		PrintUsage();
		return;
	}
	char *args=(char *)cmd->GetRawCmdline().c_str();
	args=trim(args);
	DOS_Shell temp;
	temp.CMD_DELTREE(args);
}

static void DELTREE_ProgramStart(Program * * make) {
    *make=new DELTREE;
}
#endif

#if !defined(OSFREE)
class TREE : public Program {
public:
    void Run(void) override;
private:
	void PrintUsage() {
        WriteOut(MSG_Get("PROGRAM_TREE_HELP"));
	}
};

void TREE::Run()
{
	// Hack To allow long commandlines
	ChangeToLongCmd();

	// Usage
	if (cmd->FindExist("-?", false) || cmd->FindExist("/?", false)) {
		PrintUsage();
		return;
	}
	char *args=(char *)cmd->GetRawCmdline().c_str();
	args=trim(args);
	DOS_Shell temp;
	temp.CMD_TREE(args);
}

static void TREE_ProgramStart(Program * * make) {
    *make=new TREE;
}
#endif

#if !defined(OSFREE)
class TITLE : public Program {
public:
    void Run(void) override;
private:
	void PrintUsage() {
        WriteOut(MSG_Get("PROGRAM_TITLE_HELP"));
	}
};

bool CodePageGuestToHostUTF8(char *d/*CROSS_LEN*/,const char *s/*CROSS_LEN*/);

void TITLE::Run()
{
	// Hack To allow long commandlines
	ChangeToLongCmd();

	// Usage
	if (cmd->FindExist("-?", false) || cmd->FindExist("/?", false)) {
		PrintUsage();
		return;
	}
	char *args=trim((char *)cmd->GetRawCmdline().c_str());
    char title[4096];
    if(CodePageGuestToHostUTF8(title, args)) {
        dosbox_title=title;
    } else {
        dosbox_title=args;
    }
    SetVal("dosbox", "title", dosbox_title);
    GFX_SetTitle(-1,-1,-1,false);
}

static void TITLE_ProgramStart(Program * * make) {
    *make=new TITLE;
}
#endif

#if !defined(OSFREE)
class VHDMAKE : public Program {
public:
    void Run(void) override;
private:
    const char* vhdTypes[5] = { "", "", "Fixed", "Dynamic", "Differencing" };
    uint64_t ssizetou64(const char* s_size);
	void PrintUsage() {
        const char* msg = MSG_Get("PROGRAM_VHDMAKE_HELP");
        WriteOut(msg);
	}
};

// Converts a string disk size with unit into a 64-bit unsigned integer
uint64_t VHDMAKE::ssizetou64(const char* s_size) {
    const char* sizes = "BKMGT";
    char* sd_size = _strdup(s_size);
    char* last = sd_size + strlen(s_size) - 1;
    char* c;
    uint64_t size;

    if((c = strchr((char*)sizes, toupper(*last)))) {
        *last = 0;
        size = atoll(sd_size);
        size <<= ((c - sizes) * 10);
    }
    else {
        size = atoll(sd_size);
    }
    free(sd_size);
    return size;
}

void VHDMAKE::Run()
{
    bool bOverwrite = false;
    // bool bExists = false; /* unused */
    uint32_t ret;
    char basename[256], filename[256];

	// Hack To allow long commandlines
	ChangeToLongCmd();

	// Usage
    if(cmd->FindExist("-?", false) || cmd->FindExist("/?", false) || cmd->GetCount() < 2) {
        PrintUsage();
        return;
    }

    if(cmd->FindExist("-f", true) || cmd->FindExist("-force", true))
        bOverwrite = true;

    if(cmd->FindExist("-i", true) || cmd->FindExist("-info", true)) {
        if(cmd->GetCount() > 1) {
            PrintUsage();
            return;
        }
        cmd->FindCommand(1, temp_line);
        safe_strcpy(filename, temp_line.c_str()); // image to query

        imageDiskVHD::VHDInfo* info = NULL;
        if(imageDiskVHD::GetInfo(filename, &info)) {
            WriteOut(MSG_Get("PROGRAM_VHDMAKE_NOINFO"), filename);
            return;
        }
        WriteOut(MSG_Get("PROGRAM_VHDMAKE_INFO"), filename, vhdTypes[(int)info->vhdType], info->vhdSizeMB);
        if(info->vhdType != imageDiskVHD::VHD_TYPE_FIXED)
            WriteOut(MSG_Get("PROGRAM_VHDMAKE_BLOCKSTATS"), info->allocatedBlocks, info->totalBlocks);
        else
            WriteOut(".\n");
        if(info->parentInfo != NULL) {
            uint32_t index = 0;
            imageDiskVHD::VHDInfo* p = info->parentInfo;
            while(p != NULL) {
                index++;
                for(uint32_t i = 0; i < index; i++) WriteOut(" ");
                WriteOut("child of \"%s\" (%s)", p->diskname.c_str(), vhdTypes[(int)p->vhdType]);
                if (p->vhdType != imageDiskVHD::VHD_TYPE_FIXED)
                    WriteOut(MSG_Get("PROGRAM_VHDMAKE_BLOCKSTATS"), p->allocatedBlocks, p->totalBlocks);
                else
                    WriteOut(".\n");
                p = p->parentInfo;
            }
        }
        delete info;
        return;
    }

    if(cmd->FindExist("-m", true) || cmd->FindExist("-merge", true)) {
        if(cmd->GetCount() > 1) {
            PrintUsage();
            return;
        }
        cmd->FindCommand(1, temp_line);
        safe_strcpy(basename, temp_line.c_str());
        imageDiskVHD* vhd;
        if(imageDiskVHD::Open(basename, true, (imageDisk**)&vhd) != imageDiskVHD::OPEN_SUCCESS) {
            WriteOut(MSG_Get("PROGRAM_VHDMAKE_ERROPEN"), basename);
            return;
        }
        if(vhd->vhdType != imageDiskVHD::VHD_TYPE_DIFFERENCING) {
            WriteOut(MSG_Get("PROGRAM_VHDMAKE_CANTMERGE"), basename);
            delete vhd;
            return;
        }
        imageDiskVHD::VHDInfo* info = new imageDiskVHD::VHDInfo;
        if(vhd->GetInfo(info)) {
            WriteOut(MSG_Get("PROGRAM_VHDMAKE_NOINFO"), basename);
            return;
        }
        uint32_t totalSectorsMerged, totalBlocksUpdated;
        std::string parentName = info->parentInfo->diskname;
        if(vhd->MergeSnapshot(&totalSectorsMerged, &totalBlocksUpdated)) {
            WriteOut(MSG_Get("PROGRAM_VHDMAKE_MERGEREPORT"), totalSectorsMerged, totalBlocksUpdated, basename, parentName.c_str());
            delete vhd;
            if(remove(basename))
                WriteOut(MSG_Get("PROGRAM_VHDMAKE_MERGENODELETE"), basename);
            else
                WriteOut(MSG_Get("PROGRAM_VHDMAKE_MERGEOKDELETE"));
        }
        else {
            WriteOut(MSG_Get("PROGRAM_VHDMAKE_MERGEFAILED"));
            if(totalSectorsMerged)
                WriteOut(MSG_Get("PROGRAM_VHDMAKE_MERGEWARNCORRUPTION"), parentName.c_str());
            else
                WriteOut("\n");
        }
        delete info;
        return;
    }

    if(cmd->FindExist("-c", true) || cmd->FindExist("-convert", true)) {
        if(cmd->GetCount() != 2) {
            PrintUsage();
            return;
        }
        cmd->FindCommand(1, temp_line);
        safe_strcpy(filename, temp_line.c_str()); // image to convert
        FILE* f;
        if(!(f = fopen(filename, "r"))) {
            WriteOut(MSG_Get("PROGRAM_VHDMAKE_ERROPEN"), filename);
            return;
        }
        fclose(f);
        cmd->FindCommand(2, temp_line);
        safe_strcpy(basename, temp_line.c_str()); // resulting VHD (after renaming)
        if(_access(basename, 0) == 0) {
            if(!bOverwrite) {
                WriteOut(MSG_Get("PROGRAM_VHDMAKE_FNEEDED"));
                return;
            }
            if(remove(basename)) {
                WriteOut(MSG_Get("PROGRAM_VHDMAKE_REMOVEERR"), basename);
            }
        }
        ret = imageDiskVHD::ConvertFixed(filename);
        if(ret == imageDiskVHD::OPEN_SUCCESS) {
            if (rename(filename, basename))
                WriteOut(MSG_Get("PROGRAM_VHDMAKE_RENAME"));
        }
    }
    else if(cmd->FindExist("-l", true) || cmd->FindExist("-link", true)) {
        if(cmd->GetCount() > 2) {
            PrintUsage();
            return;
        }
        cmd->FindCommand(1, temp_line);
        safe_strcpy(basename, temp_line.c_str());
        cmd->FindCommand(2, temp_line);
        safe_strcpy(filename, temp_line.c_str());
        if(basename[1] == ':' || basename[0] == '/')
            WriteOut(MSG_Get("PROGRAM_VHDMAKE_ABSPATH"));
        if(! bOverwrite && _access(filename, 0) == 0) {
            WriteOut(MSG_Get("PROGRAM_VHDMAKE_FNEEDED"));
            return;
        }
        ret = imageDiskVHD::CreateDifferencing(filename, basename);
    }
    else {
        if(cmd->GetCount() > 2) {
            PrintUsage();
            return;
        }
        char size[16];
        cmd->FindCommand(1, temp_line);
        safe_strcpy(filename, temp_line.c_str());
        cmd->FindCommand(2, temp_line);
        safe_strcpy(size, temp_line.c_str());
        uint64_t vhd_size = ssizetou64(size);
        if(!vhd_size || vhd_size < 3145728 || vhd_size > 2190433320960) {
            WriteOut(MSG_Get("PROGRAM_VHDMAKE_BADSIZE"));
            return;
        }
        if(!bOverwrite && _access(filename, 0) == 0) {
            WriteOut(MSG_Get("PROGRAM_VHDMAKE_FNEEDED"));
            return;
        }
        ret = imageDiskVHD::CreateDynamic(filename, vhd_size);
    }

    switch(ret) {
    case imageDiskVHD::UNSUPPORTED_SIZE:
        WriteOut(MSG_Get("PROGRAM_VHDMAKE_BADSIZE"));
        break;
    case imageDiskVHD::ERROR_OPENING:
        WriteOut(MSG_Get("PROGRAM_VHDMAKE_ERROPEN"), filename);
        break;
    case imageDiskVHD::ERROR_OPENING_PARENT:
        WriteOut(MSG_Get("PROGRAM_VHDMAKE_BADPARENT"), filename);
        break;
    case imageDiskVHD::ERROR_WRITING:
        WriteOut(MSG_Get("PROGRAM_VHDMAKE_WRITERR"), filename);
        break;
    case imageDiskVHD::OPEN_SUCCESS:
        WriteOut(MSG_Get("PROGRAM_VHDMAKE_SUCCESS"));
        break;
    }
}


static void VHDMAKE_ProgramStart(Program * * make) {
    *make=new VHDMAKE;
}
#endif

static int8_t hexToInt(char hex) {
    if (hex >= '0' && hex <= '9') return hex - '0';
    if (hex >= 'A' && hex <= 'F') return hex - 'A' + 10;
    if (hex >= 'a' && hex <= 'f') return hex - 'a' + 10;
    return -1; // error
}

#if !defined(OSFREE)
class COLORPGM : public Program {
public:
    void Run(void) override;
private:
	void PrintUsage() {
        WriteOut(MSG_Get("PROGRAM_COLOR_HELP"));
	}
};

void COLORPGM::Run()
{
	// Hack To allow long commandlines
	ChangeToLongCmd();

	// Usage
	if (cmd->FindExist("-?", false) || cmd->FindExist("/?", false)) {
		PrintUsage();
		return;
	}
    bool back=false;
    char fg, bg;
    int fgc=0, bgc=0;
	char *args=(char *)cmd->GetRawCmdline().c_str();
	args=trim(args);
    if (strlen(args)==2) {
        bg=args[0];
        fg=args[1];
        if (fg == bg) {
            back=true;
            dos.return_code = 1; // foreground and background color is same
        }
        else {
            if (fg=='0'||fg=='8')
                fgc=30;
            else if (fg=='1'||fg=='9')
                fgc=34;
            else if (fg=='2'||tolower(fg)=='a')
                fgc=32;
            else if (fg=='3'||tolower(fg)=='b')
                fgc=36;
            else if (fg=='4'||tolower(fg)=='c')
                fgc=31;
            else if (fg=='5'||tolower(fg)=='d')
                fgc=35;
            else if (fg=='6'||tolower(fg)=='e')
                fgc=33;
            else if (fg=='7'||tolower(fg)=='f')
                fgc=37;
            else
                back=true;
            if (bg=='0'||bg=='8')
                bgc=40;
            else if (bg=='1'||bg=='9')
                bgc=44;
            else if (bg=='2'||tolower(bg)=='a')
                bgc=42;
            else if (bg=='3'||tolower(bg)=='b')
                bgc=46;
            else if (bg=='4'||tolower(bg)=='c')
                bgc=41;
            else if (bg=='5'||tolower(bg)=='d')
                bgc=45;
            else if (bg=='6'||tolower(bg)=='e')
                bgc=43;
            else if (bg=='7'||tolower(bg)=='f')
                bgc=47;
            else
                back=true;
        }
    }
    else if(strlen(args)==1){ // Set background color to 0 if only one color is specified
        fg=args[0];
        bg='0';
        bgc=40;
        if (fg == '0') {
            back=true;
            dos.return_code = 1; // foreground and background color is same
        }
        else {
            if(fg=='8')
                fgc=30;
            else if (fg=='1'||fg=='9')
                fgc=34;
            else if (fg=='2'||tolower(fg)=='a')
                fgc=32;
            else if (fg=='3'||tolower(fg)=='b')
                fgc=36;
            else if (fg=='4'||tolower(fg)=='c')
                fgc=31;
            else if (fg=='5'||tolower(fg)=='d')
                fgc=35;
            else if (fg=='6'||tolower(fg)=='e')
                fgc=33;
            else if (fg=='7'||tolower(fg)=='f')
                fgc=37;
            else
                back=true;
        }
    }
    else if (strlen(args)==0){ // default is white character on black background
        bg='0';
        bgc=40;
        fg='7';
        fgc=37;
    }
    else
       back=true;
    if (!back) {
        bool fgl=fg>='0'&&fg<='7', bgl=bg>='0'&&bg<='7';
        WriteOut(("\033["+std::string(fgl||bgl?"0;":"")+std::string(fgl?"":"1;")+std::string(bgl?"":"5;")+std::to_string(fgc)+";"+std::to_string(bgc)+"m").c_str());
        uint8_t page = real_readb(BIOSMEM_SEG, BIOSMEM_CURRENT_PAGE);
        BIOS_NCOLS; BIOS_NROWS;
        uint8_t attr = hexToInt(bg) << 4 | hexToInt(fg);
        for(uint32_t i=0; i < nrows; i++){
            for(uint32_t j=0; j<ncols; j++){
                uint16_t get_char;
                ReadCharAttr(j, i, page, &get_char);
                WriteChar(j, i, page, get_char & 0xFF, attr, true);
            }
        }
    }
    else if(!dos.return_code) PrintUsage();
}

static void COLOR_ProgramStart(Program * * make) {
    *make=new COLORPGM;
}
#endif

alt_rgb altBGR[16], altBGR0[16], *rgbcolors = (alt_rgb*)render.pal.rgb;
bool init_altBGR = false,init_altBGR0 = false;

bool setVGAColor(const char *colorArray, int j) {
    if (!IS_VGA_ARCH||!CurMode) return false;
    const char * nextRGB = colorArray;
    int32_t rgbVal[4] = {-1,-1,-1,-1};
    if (sscanf(nextRGB, " ( %d , %d , %d)", &rgbVal[0], &rgbVal[1], &rgbVal[2]) == 3) {
        for (int i = 0; i< 3; i++) {
            if (rgbVal[i] < 0 || rgbVal[i] > 255)
                return false;
        }
    } else if (sscanf(nextRGB, " #%6x", (unsigned int*)(&rgbVal[3])) == 1) {
        if (rgbVal[3] < 0 || rgbVal[3] > 0xFFFFFF)
            return false;
        for (int i = 2; i >= 0; i--) {
            rgbVal[i] = rgbVal[3]&255;
            rgbVal[3] >>= 8;
        }
    } else
        return false;
    IO_ReadB(mem_readw(BIOS_VIDEO_PORT)+6);
    IO_WriteB(VGAREG_ACTL_ADDRESS, j+32);
    uint8_t imap=IO_ReadB(VGAREG_ACTL_READ_DATA);
    IO_WriteB(VGAREG_DAC_WRITE_ADDRESS, imap);
    IO_WriteB(VGAREG_DAC_DATA, rgbVal[0] >> 2);
    IO_WriteB(VGAREG_DAC_DATA, rgbVal[1] >> 2);
    IO_WriteB(VGAREG_DAC_DATA, rgbVal[2] >> 2);
    rgbcolors[j].red = rgbVal[0] & 0xFF;
    rgbcolors[j].green = rgbVal[1] & 0xFF;
    rgbcolors[j].blue = rgbVal[2] & 0xFF;
    altBGR0[j].red = rgbVal[0];
    altBGR0[j].green = rgbVal[1];
    altBGR0[j].blue = rgbVal[2];
    return true;
}

#if defined(USE_TTF)
extern alt_rgb altBGR1[16];
extern bool colorChanged;
bool setColors(const char *colorArray, int n);
void resetFontSize();
#endif

#if !defined(OSFREE)
bool get_pal = false;
class SETCOLOR : public Program {
public:
    void Run(void) override;
private:
	void PrintUsage() {
        WriteOut(MSG_Get("PROGRAM_SETCOLOR_HELP"));
	}
};

void SETCOLOR::Run()
{
	// Hack To allow long commandlines
	ChangeToLongCmd();

    if (!get_pal){
        for (uint8_t i=0; i<16; i++){
            altBGR0[i].red = rgbcolors[i].red;
            altBGR0[i].green = rgbcolors[i].green;
            altBGR0[i].blue = rgbcolors[i].blue;
#ifdef USE_TTF
            altBGR1[i].red = rgbcolors[i].red;
            altBGR1[i].green = rgbcolors[i].green;
            altBGR1[i].blue = rgbcolors[i].blue;
#endif
            get_pal = true;
        }
    }

	// Usage
	if (cmd->FindExist("-?", false) || cmd->FindExist("/?", false)) {
		PrintUsage();
		return;
	}
	char *args=(char *)cmd->GetRawCmdline().c_str();
	if (*args) {
		args=trim(args);
		char *p = strchr(args, ' ');
		if (p!=NULL)
			*p=0;
		int i=atoi(args);
		if (!strcasecmp(args,"MONO")) {
			if (p==NULL)
				WriteOut(MSG_Get("PROGRAM_SETCOLOR_STATUS"),CurMode->mode==7? MSG_Get("PROGRAM_SETCOLOR_ACTIVE"):CurMode->mode==3? MSG_Get("PROGRAM_SETCOLOR_INACTIVE"): MSG_Get("PROGRAM_SETCOLOR_UNAVAILABLE"),CurMode->mode);
			else if (!strcmp(trim(p+1),"+")) {
				if (CurMode->mode!=7) INT10_SetVideoMode(7);
				WriteOut(CurMode->mode==7? MSG_Get("PROGRAM_SETCOLOR_MONO_MODE7"): MSG_Get("PROGRAM_SETCOLOR_MONO_FAIL"));
			} else if (!strcmp(trim(p+1),"-")) {
				if (CurMode->mode!=3) INT10_SetVideoMode(3);
				WriteOut(CurMode->mode==3? MSG_Get("PROGRAM_SETCOLOR_MONO_MODE3"):MSG_Get("PROGRAM_SETCOLOR_MONO_FAIL"));
			} else
				WriteOut(MSG_Get("PROGRAM_SETCOLOR_MONO_SYNTAX"),trim(p+1));
		} else if (!strcmp(args,"0")||!strcmp(args,"00")||!strcmp(args,"+0")||!strcmp(args,"-0")||(i>0&&i<16)) {
			if (p==NULL) {
#if defined(USE_TTF)
                bool colornul = staycolors || (IS_VGA_ARCH && (altBGR1[i].red > 4 || altBGR1[i].green > 4 || altBGR1[i].blue > 4) && rgbcolors[i].red < 5 && rgbcolors[i].green < 5 && rgbcolors[i].blue < 5);
                altBGR[i].red = colornul||(colorChanged&&!IS_VGA_ARCH)?altBGR1[i].red:rgbcolors[i].red;
                altBGR[i].green = colornul||(colorChanged&&!IS_VGA_ARCH)?altBGR1[i].green:rgbcolors[i].green;
                altBGR[i].blue = colornul||(colorChanged&&!IS_VGA_ARCH)?altBGR1[i].blue:rgbcolors[i].blue;
                WriteOut(MSG_Get("PROGRAM_SETCOLOR_COLOR"),i,altBGR0[i].red,altBGR0[i].green,altBGR0[i].blue,altBGR0[i].red,altBGR0[i].green,altBGR0[i].blue);
#else
                WriteOut(MSG_Get("PROGRAM_SETCOLOR_COLOR"),i,rgbcolors[i].red,rgbcolors[i].green,rgbcolors[i].blue,rgbcolors[i].red,rgbcolors[i].green,rgbcolors[i].blue);
#endif
            }
		} else {
			WriteOut(MSG_Get("PROGRAM_SETCOLOR_INVALID_NUMBER"), trim(args));
			DOS_SetError(DOSERR_DATA_INVALID);
			return;
		} if (p!=NULL&&strcasecmp(args,"MONO")) {
			char value[128];
			if (!strcmp(trim(p+1),"-")) {
				strcpy(value,i==0?"#000000":i==1?"#0000aa":i==2?"#00aa00":i==3?"#00aaaa":i==4?"#aa0000":i==5?"#aa00aa":i==6?"#aa5500":i==7?"#aaaaaa":i==8?"#555555":i==9?"#5555ff":i==10?"#55ff55":i==11?"#55ffff":i==12?"#ff5555":i==13?"#ff55ff":i==14?"#ffff55":"#ffffff");
            } else if (!strcmp(trim(p+1),"+")) {
                Section_prop * ttf_section=static_cast<Section_prop *>(control->GetSection("ttf"));
                const char * colors = ttf_section->Get_string("colors");
                const char * nextRGB = *colors ? (colors + (*colors == '+'?1:0)) : "#000000 #0000aa #00aa00 #00aaaa #aa0000 #aa00aa #aa5500 #aaaaaa #555555 #5555ff #55ff55 #55ffff #ff5555 #ff55ff #ffff55 #ffffff";
                int rgbVal[3] = {-1,-1,-1};
                for (int colNo = 0; colNo <= i; colNo++) {
                    if (sscanf(nextRGB, " ( %d , %d , %d)", &rgbVal[0], &rgbVal[1], &rgbVal[2]) == 3) {
                        sprintf(value,"(%d,%d,%d)",rgbVal[0],rgbVal[1],rgbVal[2]);
                        while (*nextRGB != ')')
                            nextRGB++;
                        nextRGB++;
                    } else if (sscanf(nextRGB, " #%6x", (unsigned int*)(&rgbVal[0])) == 1) {
                        sprintf(value,"#%6x",rgbVal[0]);
                        nextRGB = strchr(nextRGB, '#') + 7;
                    } else {
                        WriteOut(MSG_Get("PROGRAM_SETCOLOR_INVALID_VALUE"),nextRGB);
                        return;
                    }
                }
            } else {
				strncpy(value,trim(p+1),127);
				value[127]=0;
			}
#if defined(USE_TTF)
			if (!ttf.inUse) {
#endif
                if (!IS_VGA_ARCH)
                    WriteOut(MSG_Get("PROGRAM_SETCOLOR_NOT_SUPPORTED"));
                else if (setVGAColor(value, i))
                    //WriteOut("Color %d: (%d,%d,%d) or #%02x%02x%02x\n",i,rgbcolors[i].red,rgbcolors[i].green,rgbcolors[i].blue,rgbcolors[i].red,rgbcolors[i].green,rgbcolors[i].blue);
                    WriteOut(MSG_Get("PROGRAM_SETCOLOR_COLOR"),i,altBGR0[i].red,altBGR0[i].green,altBGR0[i].blue,altBGR0[i].red,altBGR0[i].green,altBGR0[i].blue);
                else
                    WriteOut(MSG_Get("PROGRAM_SETCOLOR_INVALID_VALUE"),value);
#if defined(USE_TTF)
			} else if (setColors(value,i)) {
                bool colornul = staycolors || (IS_VGA_ARCH && (altBGR1[i].red > 4 || altBGR1[i].green > 4 || altBGR1[i].blue > 4) && rgbcolors[i].red < 5 && rgbcolors[i].green < 5 && rgbcolors[i].blue < 5);
                altBGR[i].red = (colornul||(colorChanged&&!IS_VGA_ARCH))?altBGR1[i].red:rgbcolors[i].red;
                altBGR[i].green = (colornul||(colorChanged&&!IS_VGA_ARCH))?altBGR1[i].green:rgbcolors[i].green;
                altBGR[i].blue = (colornul||(colorChanged&&!IS_VGA_ARCH))?altBGR1[i].blue:rgbcolors[i].blue;
				WriteOut(MSG_Get("PROGRAM_SETCOLOR_COLOR"),i,altBGR[i].red,altBGR[i].green,altBGR[i].blue,altBGR[i].red,altBGR[i].green,altBGR[i].blue);
				resetFontSize();
			} else
				WriteOut(MSG_Get("PROGRAM_SETCOLOR_INVALID_VALUE"),value);
#endif
			}
	} else {
        WriteOut(MSG_Get("PROGRAM_SETCOLOR_STATUS"), CurMode->mode == 7 ? MSG_Get("PROGRAM_SETCOLOR_ACTIVE") : CurMode->mode == 3 ? MSG_Get("PROGRAM_SETCOLOR_INACTIVE") : MSG_Get("PROGRAM_SETCOLOR_UNAVAILABLE"), CurMode->mode);
		for (int i = 0; i < 16; i++) {
#if defined(USE_TTF)
            bool colornul = staycolors || (IS_VGA_ARCH && (altBGR1[i].red > 4 || altBGR1[i].green > 4 || altBGR1[i].blue > 4) && rgbcolors[i].red < 5 && rgbcolors[i].green < 5 && rgbcolors[i].blue < 5);
            altBGR[i].red = colornul||(colorChanged&&!IS_VGA_ARCH)?altBGR1[i].red:rgbcolors[i].red;
            altBGR[i].green = colornul||(colorChanged&&!IS_VGA_ARCH)?altBGR1[i].green:rgbcolors[i].green;
            altBGR[i].blue = colornul||(colorChanged&&!IS_VGA_ARCH)?altBGR1[i].blue:rgbcolors[i].blue;
			WriteOut(MSG_Get("PROGRAM_SETCOLOR_COLOR"),i,altBGR[i].red,altBGR[i].green,altBGR[i].blue,altBGR[i].red,altBGR[i].green,altBGR[i].blue);
#else
			WriteOut(MSG_Get("PROGRAM_SETCOLOR_COLOR"),i,rgbcolors[i].red,rgbcolors[i].green,rgbcolors[i].blue,rgbcolors[i].red,rgbcolors[i].green,rgbcolors[i].blue);
#endif
        }
	}
}

static void SETCOLOR_ProgramStart(Program * * make) {
    *make=new SETCOLOR;
}
#endif

#if C_DEBUG
# if !defined(OSFREE)
extern Bitu int2fdbg_hook_callback;
class INT2FDBG : public Program {
	public:
		void Run(void) override;
	private:
		void PrintUsage() {
			WriteOut(MSG_Get("PROGRAM_INT2FDBG_HELP"));
		}
};

void INT2FDBG::Run()
{
	// Hack To allow long commandlines
	ChangeToLongCmd();

	if (!cmd->GetCount()) {
		if (int2fdbg_hook_callback == 0)
			WriteOut(MSG_Get("PROGRAM_INT2FDBG_NOT_SET"));
		else
			WriteOut(MSG_Get("PROGRAM_INT2FDBG_ALREADY"));
		return;
	}

	// Usage
	if (!cmd->GetCount() || cmd->FindExist("-?", false) || cmd->FindExist("/?", false)) {
		PrintUsage();
		return;
	}
	char *args=(char *)cmd->GetRawCmdline().c_str();
	args=trim(args);
	DOS_Shell temp;
	temp.CMD_INT2FDBG(args);
}

static void INT2FDBG_ProgramStart(Program * * make) {
	*make=new INT2FDBG;
}
# endif
#endif

#if defined (WIN32)
extern bool ctrlbrk;
extern std::string startincon;
#endif
#if defined (WIN32) && !defined(HX_DOS)
#include <sstream>
#include <shellapi.h>
SHELLEXECUTEINFO lpExecInfo;

void EndStartProcess() {
    if(lpExecInfo.hProcess!=NULL) {
        DWORD exitCode;
        GetExitCodeProcess(lpExecInfo.hProcess, &exitCode);
        if (exitCode==STILL_ACTIVE)
            TerminateProcess(lpExecInfo.hProcess, 0);
    }
    ctrlbrk=false;
}
#endif

void zipSetCurrentTime(zip_fileinfo &zi);
int zipOutOpenFile(zipFile zf,const char *zfname,zip_fileinfo &zi,const bool compress);

const char * TranslateHostPath(const char * arg, bool next = false);
#if !defined(OSFREE)
class START : public Program {
public:
    void Run() override {
        if(control->SecureMode()) {
            WriteOut(MSG_Get("PROGRAM_CONFIG_SECURE_DISALLOW"));
            return;
        }

        // Hack To allow long commandlines
        ChangeToLongCmd();

        // Usage
        if (!cmd->GetCount()||(cmd->GetCount()==1 && (cmd->FindExist("-?", false) || cmd->FindExist("/?", false)))) {
            PrintUsage();
            return;
        }
        char *args=(char *)cmd->GetRawCmdline().c_str();
        args=trim(args);
        char *cmd = strlen(args)?args:NULL;
        if (cmd!=NULL&&strlen(cmd)>1&&cmd[0]=='"'&&cmd[1]==' ') {
            cmd++;
            while (cmd[0]==' ') cmd++;
            cmd--;
            cmd[0]='"';
        }
#if defined(WIN32) && !defined(HX_DOS)
        char *cmdstr = cmd==NULL?NULL:(char *)strstr(cmd, cmd[0]=='"'?"\" ":" ");
        char buf[CROSS_LEN], dir[CROSS_LEN+15], str[CROSS_LEN*2];
        int k=0;
        if (cmdstr!=NULL) {
            if (*cmdstr=='\"') cmdstr++;
            while (*cmdstr==' ') {k++;*cmdstr++=0;}
        }
        int state = cmd==NULL?0:!strcmp(cmd,"-")||!strcasecmp(cmd,"/min")||!strcasecmp(cmd,"-min")?1:!strcmp(cmd,"+")||!strcasecmp(cmd,"/max")||!strcasecmp(cmd,"-max")?2:!strcasecmp(cmd,"_")||!strcasecmp(cmd,"/hid")||!strcasecmp(cmd,"-hid")?3:0;
        if (state > 0) {
            k=0;
            cmd = cmdstr;
            if (cmd!=NULL&&strlen(cmd)>1&&cmd[0]=='"'&&cmd[1]==' ') {
                cmd++;
                while (cmd[0]==' ') cmd++;
                cmd--;
                cmd[0]='"';
            }
            if ((cmdstr = cmd==NULL?NULL:(char *)strstr(cmd, cmd[0]=='"'?"\" ":" "))!=NULL) {
                if (*cmdstr=='\"') cmdstr++;
                while (*cmdstr==' ') {k++;*cmdstr++=0;}
            }
        }
        if (cmd!=NULL) {
            char *ret, *ret0, *ret1, *ret2, *ret3, *ret4;
            ret0 = strchr(cmd, '/');
            ret1 = strchr(cmd, '|');
            ret2 = strchr(cmd, '<');
            ret3 = strchr(cmd, '>');
            ret4 = strchr(cmd, ' ');
            ret = ret0>cmd?ret0:NULL;
            if (ret1!=NULL && (ret == NULL || ret1<ret0)) ret=ret1;
            if (ret2!=NULL && (ret == NULL || ret2<ret0)) ret=ret2;
            if (ret3!=NULL && (ret == NULL || ret3<ret0)) ret=ret3;
            if (ret4!=NULL && ret!=NULL && ret4<ret) ret=ret4;
            if (ret!=NULL&&!(ret==ret0&&ret>cmd&&*(ret-1)==':')) {
                strcpy(buf, cmdstr==NULL?"":cmdstr);
                strcpy(str, ret);
                if (k<1) k=1;
                for (int i=0; i<k; i++) strcat(str, " ");
                strcat(str, buf);
                cmdstr=str;
                *ret='\0';
                if (*cmd=='"'&&strlen(cmdstr)>0&&cmdstr[strlen(cmdstr)-2]=='"') {
                    cmd++;
                    cmdstr[strlen(cmdstr)-2]='\0';
                }
            }
        }
        if (cmd==NULL || !strlen(cmd) || !strcmp(cmd,"?") || !strcmp(cmd,"/") || !strcmp(cmd,"/?") || !strcmp(cmd,"-?")) {
            PrintUsage();
            DOS_SetError(0);
            return;
        }
        int sw = state==0?SW_SHOW:state==1?SW_MINIMIZE:state==2?SW_MAXIMIZE:SW_HIDE;
        bool match=false;
        std::istringstream in(startincon);
        if (in)	for (std::string command; in >> command; ) {
            if (!strcasecmp(cmd,command.c_str())||!strcasecmp(cmd,("\""+command+"\"").c_str())) {
                match=true;
                break;
            }
        }
        lpExecInfo.cbSize  = sizeof(SHELLEXECUTEINFO);
        lpExecInfo.fMask=SEE_MASK_DOENVSUBST|SEE_MASK_NOCLOSEPROCESS;
        lpExecInfo.hwnd = NULL;
        lpExecInfo.lpVerb = "open";
        lpExecInfo.lpDirectory = NULL;
        lpExecInfo.nShow = sw;
        lpExecInfo.hInstApp = (HINSTANCE) SE_ERR_DDEFAIL;
        if (match) {
            strcpy(dir, strcasecmp(cmd,"for")?"/C \"":"/C \"(");
            strcat(dir, cmd);
            strcat(dir, " ");
            if (cmdstr!=NULL) strcat(dir, TranslateHostPath(cmdstr));
            if (!strcasecmp(cmd,"for")) strcat(dir, ")");
            strcat(dir, " & echo( & echo ");
            strcat(dir, MSG_Get("PROGRAM_START_COMPLETED"));
            strcat(dir," & pause\"");
            lpExecInfo.lpFile = "CMD.EXE";
            lpExecInfo.lpParameters = dir;
        } else {
            lpExecInfo.lpFile = cmd==NULL?NULL:TranslateHostPath(cmd);
            lpExecInfo.lpParameters = cmdstr==NULL?NULL:TranslateHostPath(cmdstr, true);
        }
        bool setdir=false;
        char winDirCur[512], winDirNew[512];
        if (GetCurrentDirectory(512, winDirCur)&&Drives[DOS_GetDefaultDrive()]&&(!strncmp(Drives[DOS_GetDefaultDrive()]->GetInfo(),"local ",6)||!strncmp(Drives[DOS_GetDefaultDrive()]->GetInfo(),"CDRom ",6))) {
            Overlay_Drive *ddp = dynamic_cast<Overlay_Drive*>(Drives[DOS_GetDefaultDrive()]);
            strcpy(winDirNew, ddp!=NULL?ddp->getOverlaydir():Drives[DOS_GetDefaultDrive()]->GetBaseDir());
            strcat(winDirNew, Drives[DOS_GetDefaultDrive()]->curdir);
            if (SetCurrentDirectory(winDirNew)) setdir=true;
        }
        if (!startquiet) WriteOut(MSG_Get("PROGRAM_START_COMMAND"), cmd);
        ShellExecuteEx(&lpExecInfo);
        int ErrorCode = GetLastError();
        if (setdir) SetCurrentDirectory(winDirCur);
        if (startwait && lpExecInfo.hProcess!=NULL) {
            DWORD exitCode;
            BOOL ret;
            int count=0;
            ctrlbrk=false;
            inshell=true;
            do {
                ret=GetExitCodeProcess(lpExecInfo.hProcess, &exitCode);
                CALLBACK_Idle();
                if (ctrlbrk) {
                    uint8_t c;uint16_t n=1;
                    DOS_ReadFile (STDIN,&c,&n);
                    if (c == 3) WriteOut("^C\r\n");
                    EndStartProcess();
                    exitCode=0;
                    break;
                }
                if (++count==20000&&ret&&exitCode==STILL_ACTIVE&&!startquiet) WriteOut(MSG_Get("PROGRAM_START_CTRLC"));
            } while (ret!=0&&exitCode==STILL_ACTIVE);
            ErrorCode = GetLastError();
            CloseHandle(lpExecInfo.hProcess);
            inshell=false;
        }
        DOS_SetError(ErrorCode);
#else
        if (cmd==NULL || !strlen(cmd) || !strcmp(cmd,"?") || !strcmp(cmd,"/") || !strcmp(cmd,"/?") || !strcmp(cmd,"-?") || !strcasecmp(cmd,"/open") || !strcasecmp(cmd,"-open")) {
            PrintUsage();
            DOS_SetError(0);
            return;
        }
        if (!startquiet) WriteOut(MSG_Get("PROGRAM_START_COMMAND"), cmd);
        bool open=false;
        if (!strncasecmp(cmd, "/open ", 5) || !strncasecmp(cmd, "-open ", 6)) {
            open=true;
            cmd+=5;
        }
        cmd=trim((char *)TranslateHostPath(cmd));
        int ret=0;
#if defined(LINUX) || defined(MACOSX)
        ret=system(((open?
#if defined(LINUX)
        "xdg-open "
#else
        "open "
#endif
        :"")+std::string(cmd)+(startwait||(strlen(cmd)>2&&!strcmp(cmd+strlen(cmd)-2," &"))?"":" &")).c_str());
#else
        WriteOut(MSG_Get("PROGRAM_START_HOST_ERROR"));
        return;
#endif
        if (ret==-1) {
            WriteOut(MSG_Get("PROGRAM_START_LAUNCH_ERROR"));
            return;
        }
        DOS_SetError(ret);
#endif
    }

private:
    void PrintUsage() {
#if defined(WIN32)
        WriteOut(MSG_Get("PROGRAM_START_HELP_WIN"), startincon.c_str());
#else
        WriteOut(MSG_Get("PROGRAM_START_HELP"));
#endif
    }
};

void START_ProgramStart(Program **make)
{
	*make = new START;
}
#endif

#define MAX_FLAGS 512
char *g_flagged_files[MAX_FLAGS]; //global array to hold flagged files
int flagged_backup(char *zip)
{
	unsigned char buffer[4096];
	char zipfile[CROSS_LEN];
	int ret = 0;
	int i;

	bool compresssaveparts = static_cast<Section_prop *>(control->GetSection("dosbox"))->Get_bool("compresssaveparts");

	strcpy(zipfile, zip);
	if (strstr(zipfile, ".sav"))
		strcpy(strstr(zipfile, ".sav"), ".dat");

	i=0;
	while (i < MAX_FLAGS && g_flagged_files[i] == NULL) i++;
	if (i < MAX_FLAGS) {
		zipFile zf;
		{
			const char *global_comment = "DOSBox-X flagged file save state";
			zlib_filefunc64_def ffunc;
#ifdef USEWIN32IOAPI
			fill_win32_filefunc64A(&ffunc);
#else
			fill_fopen64_filefunc(&ffunc);
#endif
			remove(zipfile);
			zf = zipOpen2_64(zipfile,APPEND_STATUS_CREATE,&global_comment,&ffunc);
		}
		if (zf != NULL) {
			while (i < MAX_FLAGS) {
				if (g_flagged_files[i] != NULL) {
					uint16_t handle = 0;
					if (DOS_FindDevice(("\""+std::string(g_flagged_files[i])+"\"").c_str()) != DOS_DEVICES || !DOS_OpenFile(("\""+std::string(g_flagged_files[i])+"\"").c_str(),0,&handle)) {
						LOG_MSG(MSG_Get("SHELL_CMD_FILE_NOT_FOUND"),g_flagged_files[i]);
						i++;
						continue;
					}

					zip_fileinfo zi; zipSetCurrentTime(zi);
					if (zipOutOpenFile(zf,g_flagged_files[i],zi,compresssaveparts) == ZIP_OK) {
						zip_ostreambuf zos(zf,compresssaveparts);

						do {
							uint16_t n = sizeof(buffer);
							DOS_ReadFile(handle,buffer,&n);
							if (n == 0) break;
							if (zos.xsputn((zip_ostreambuf::char_type*)buffer,n) < n) break;
						} while(1);

						zos.close();
					}

					DOS_CloseFile(handle);
				}

				i++;
			}
			zipClose(zf,NULL);
		}
	}

	return ret;
}

int flagged_restore(char* zip)
{
	unsigned char buffer[4096];
	unz_file_info64 file_info;
	char zipfile[MAX_FLAGS];
	int ret = 0;
	int i;

	strcpy(zipfile, zip);
	if (strstr(zipfile, ".sav"))
		strcpy(strstr(zipfile, ".sav"), ".dat");
	i=0;
	while (i < MAX_FLAGS && g_flagged_files[i] == NULL) i++;
	if (i < MAX_FLAGS) {
		unzFile zf;
		{
			zlib_filefunc64_def ffunc;
#ifdef USEWIN32IOAPI
			fill_win32_filefunc64A(&ffunc);
#else
			fill_fopen64_filefunc(&ffunc);
#endif
			zf = unzOpen2_64(zipfile,&ffunc);
		}
		if (zf != NULL) {
			while (i < MAX_FLAGS) {
				if (g_flagged_files[i] != NULL) {
					if (DOS_FindDevice(("\""+std::string(g_flagged_files[i])+"\"").c_str()) != DOS_DEVICES) {
						LOG_MSG(MSG_Get("SHELL_CMD_FILE_NOT_FOUND"),g_flagged_files[i]);
						continue;
					}

					if (unzLocateFile(zf,g_flagged_files[i],2/*case insensitive*/) == UNZ_OK &&
						unzGetCurrentFileInfo64(zf,&file_info,NULL,0,NULL,0,NULL,0) == UNZ_OK) {
						if (unzOpenCurrentFile(zf) == UNZ_OK) {
							zip_istreambuf zis(zf);

							uint16_t handle=0;
							if (DOS_CreateFile(("\""+std::string(g_flagged_files[i])+"\"").c_str(),0,&handle)) {
								do {
									uint16_t n = zis.xsgetn((zip_istreambuf::char_type*)buffer,sizeof(buffer));
									if (n == 0) break;
									DOS_WriteFile(handle,(uint8_t*)buffer,&n);
									if (n == 0) break;
								} while (1);
								DOS_CloseFile(handle);
							}

							zis.close();
						}
					}
				}

				i++;
			}
			unzClose(zf);
		}
	}

	return ret;
}

#if !defined(OSFREE)
class FLAGSAVE : public Program
{
public:

    void Run(void) override
    {
        std::string file_to_flag;
        int i, lf;
        bool force=false, remove=false;

        if (cmd->FindExist("-?", false) || cmd->FindExist("/?", false)) {
            printHelp();
            return;
        }
        if (cmd->FindExist("/f", true))
            force=true;
        if (cmd->FindExist("/r", true))
            remove=true;
        if (cmd->FindExist("/u", true))
        {
            for (i = 0; i < MAX_FLAGS; i++)
            {
                if (g_flagged_files[i] != NULL)
                    g_flagged_files[i] = NULL;
            }
            WriteOut(MSG_Get("PROGRAM_FLAGSAVE_UNFLAGALL"));
            return;
        }
        else if (cmd->GetCount())
        {
            for (unsigned int i=1; i<=cmd->GetCount(); i++) {
                cmd->FindCommand(i,temp_line);
                uint8_t drive;
                char fullname[DOS_PATHLENGTH], flagfile[CROSS_LEN];

                strcpy(flagfile, temp_line.c_str());
                if (*flagfile&&DOS_MakeName(((flagfile[0]!='\"'?"\"":"")+std::string(flagfile)+(flagfile[strlen(flagfile)-1]!='\"'?"\"":"")).c_str(), fullname, &drive))
                {
                    sprintf(flagfile, "%c:\\%s", drive+'A', fullname);
                    if (remove) {
                        for (lf = 0; lf < MAX_FLAGS; lf++)
                        {
                            if (g_flagged_files[lf] != NULL && !strcasecmp(g_flagged_files[lf], flagfile))
                            {
                                WriteOut(MSG_Get("PROGRAM_FLAGSAVE_UNFLAGGED"), g_flagged_files[lf]);
                                free(g_flagged_files[lf]);
                                g_flagged_files[lf] = NULL;
                                break;
                            }
                        }
                        continue;
                    }
                    if (!force && !DOS_FileExists(("\""+std::string(flagfile)+"\"").c_str())) {
                        WriteOut(MSG_Get("SHELL_CMD_FILE_NOT_FOUND"), flagfile);
                        continue;
                    }
                    bool found=false;
                    for (lf = 0; lf < MAX_FLAGS; lf++)
                    {
                        if (g_flagged_files[lf] == NULL)
                            continue;
                        if (!strcasecmp(g_flagged_files[lf], flagfile))
                        {
                            WriteOut(MSG_Get("PROGRAM_FLAGSAVE_FLAGGED"), flagfile);
                            found=true;
                        }
                    }
                    if (found) continue;
                    for (lf = 0; lf < MAX_FLAGS; lf++)
                    {
                        if (g_flagged_files[lf] == NULL)
                            break;
                    }
                    if (lf == MAX_FLAGS)
                    {
                        WriteOut(MSG_Get("PROGRAM_FLAGSAVE_TOOMANY"));
                        return;
                    }
                    g_flagged_files[lf] = (char*)malloc(strlen(flagfile) + 1);
                    strcpy(g_flagged_files[lf], flagfile);
                    WriteOut(MSG_Get("PROGRAM_FLAGSAVE_SAVED"), g_flagged_files[lf]);
                } else
                    WriteOut(MSG_Get("SHELL_CMD_FILE_NOT_FOUND"), flagfile);
            }
            return;
        }
        else
        {
            WriteOut(MSG_Get("PROGRAM_FLAGSAVE_LIST"));
            for (i = 0; i < MAX_FLAGS; i++)
            {
                if (g_flagged_files[i])
                    WriteOut("%s\n", g_flagged_files[i]);
            }
            return;
        }
    }
    void printHelp()
    {
        WriteOut(MSG_Get("PROGRAM_FLAGSAVE_HLP"));
    }
};

static void FLAGSAVE_ProgramStart(Program** make)
{
    *make = new FLAGSAVE;
}
#endif

void Add_VFiles(bool usecp) {
#if !defined(OSFREE)
	VFILE_Register("PATCHING", nullptr, 0, "/");
	VFILE_Register("TEXTUTIL", nullptr, 0, "/");
#endif
	VFILE_Register("SYSTEM", nullptr, 0, "/");
	VFILE_Register("DEBUG", nullptr, 0, "/");
#if !defined(OSFREE)
	VFILE_Register("DOS", nullptr, 0, "/");
	VFILE_Register("CPI", nullptr, 0, "/");
#endif
	VFILE_Register("BIN", nullptr, 0, "/");
#if !defined(OSFREE)
	VFILE_Register("4DOS", nullptr, 0, "/");
#endif

#if !defined(OSFREE)
	std::string dirname="drivez";
	std::string path = ".";
	path += CROSS_FILESPLIT;
	path += dirname;
	getdrivezpath(path, dirname);
	drivezRegister(path, "/", usecp);
#endif

#if !defined(OSFREE)
	PROGRAMS_MakeFile("HELP.COM",HELP_ProgramStart,"/SYSTEM/");
	PROGRAMS_MakeFile("INTRO.COM",INTRO_ProgramStart,"/SYSTEM/");
#endif
	PROGRAMS_MakeFile("IMGMOUNT.COM", IMGMOUNT_ProgramStart,"/SYSTEM/");
#if !defined(OSFREE)
	PROGRAMS_MakeFile("IMGMAKE.COM", IMGMAKE_ProgramStart,"/SYSTEM/");
	PROGRAMS_MakeFile("IMGSWAP.COM", IMGSWAP_ProgramStart,"/SYSTEM/");
#endif
#if !defined(OSFREE)
	PROGRAMS_MakeFile("MOUNT.COM",MOUNT_ProgramStart,"/SYSTEM/");
#endif
	PROGRAMS_MakeFile("BOOT.COM",BOOT_ProgramStart,"/SYSTEM/");
#if !defined(OSFREE)
	PROGRAMS_MakeFile("CONFIG.COM",CONFIG_ProgramStart,"/SYSTEM/");
	PROGRAMS_MakeFile("COUNTRY.COM",COUNTRY_ProgramStart,"/SYSTEM/");
#endif
	PROGRAMS_MakeFile("COMMAND.COM",SHELL_ProgramStart);
	internal_program = true;
#if !defined(OSFREE)
	if (usecp && prepared) VFILE_Register("AUTOEXEC.BAT",(uint8_t *)autoexec_data,(uint32_t)strlen(autoexec_data));
	if (prepared) VFILE_Register("CONFIG.SYS",(uint8_t *)config_data,(uint32_t)strlen(config_data));
	internal_program = false;
	PROGRAMS_MakeFile("RE-DOS.COM",REDOS_ProgramStart,"/SYSTEM/");
	PROGRAMS_MakeFile("RESCAN.COM",RESCAN_ProgramStart,"/SYSTEM/");
# if defined(WIN32) && !defined(HX_DOS) || defined(LINUX) || defined(MACOSX)
	if (startcmd) PROGRAMS_MakeFile("START.COM", START_ProgramStart,"/SYSTEM/");
# endif
#endif

#if !defined(OSFREE)
	if (machine == MCH_CGA) PROGRAMS_MakeFile("CGASNOW.COM",CGASNOW_ProgramStart,"/TEXTUTIL/");
#endif
	PROGRAMS_MakeFile("VFRCRATE.COM",VFRCRATE_ProgramStart,"/DEBUG/");

	if (IS_VGA_ARCH && svgaCard != SVGA_None)
		PROGRAMS_MakeFile("VESAMOED.COM",VESAMOED_ProgramStart,"/DEBUG/");

	if (!IS_PC98_ARCH) {
		PROGRAMS_MakeFile("LOADROM.COM", LOADROM_ProgramStart,"/DEBUG/");
#if !defined(OSFREE)
		PROGRAMS_MakeFile("KEYB.COM", KEYB_ProgramStart,"/DOS/");
		PROGRAMS_MakeFile("MODE.COM", MODE_ProgramStart,"/DOS/");
		PROGRAMS_MakeFile("MOUSE.COM", MOUSE_ProgramStart,"/DOS/");
		PROGRAMS_MakeFile("SETCOLOR.COM", SETCOLOR_ProgramStart,"/BIN/");
#endif
	}

	if (IS_VGA_ARCH) {
#if !defined(OSFREE)
		PROGRAMS_MakeFile("80X60.COM", TEXT80X60_ProgramStart,"/TEXTUTIL/");
		PROGRAMS_MakeFile("80X50.COM", TEXT80X50_ProgramStart,"/TEXTUTIL/");
		PROGRAMS_MakeFile("80X43.COM", TEXT80X43_ProgramStart,"/TEXTUTIL/");
		PROGRAMS_MakeFile("80X25.COM", TEXT80X25_ProgramStart,"/TEXTUTIL/");
		PROGRAMS_MakeFile("132X60.COM", TEXT132X60_ProgramStart,"/TEXTUTIL/");
		PROGRAMS_MakeFile("132X50.COM", TEXT132X50_ProgramStart,"/TEXTUTIL/");
		PROGRAMS_MakeFile("132X43.COM", TEXT132X43_ProgramStart,"/TEXTUTIL/");
		PROGRAMS_MakeFile("132X25.COM", TEXT132X25_ProgramStart,"/TEXTUTIL/");
		PROGRAMS_MakeFile("DCGA.COM", DCGA_ProgramStart,"/TEXTUTIL/");
#endif
	}

#if !defined(OSFREE)
	PROGRAMS_MakeFile("COLOR.COM",COLOR_ProgramStart,"/BIN/");
	PROGRAMS_MakeFile("TITLE.COM",TITLE_ProgramStart,"/BIN/");
	PROGRAMS_MakeFile("VHDMAKE.COM",VHDMAKE_ProgramStart,"/BIN/");
	PROGRAMS_MakeFile("LS.COM",LS_ProgramStart,"/BIN/");
	PROGRAMS_MakeFile("ADDKEY.COM",ADDKEY_ProgramStart,"/BIN/");
	PROGRAMS_MakeFile("CFGTOOL.COM",CFGTOOL_ProgramStart,"/SYSTEM/");
	PROGRAMS_MakeFile("FLAGSAVE.COM", FLAGSAVE_ProgramStart,"/SYSTEM/");
# if defined C_DEBUG
	PROGRAMS_MakeFile("NMITEST.COM",NMITEST_ProgramStart,"/DEBUG/");
	PROGRAMS_MakeFile("INT2FDBG.COM",INT2FDBG_ProgramStart,"/DEBUG/");
	PROGRAMS_MakeFile("BIOSTEST.COM", BIOSTEST_ProgramStart,"/DEBUG/");
# endif
	PROGRAMS_MakeFile("A20GATE.COM",A20GATE_ProgramStart,"/DEBUG/");
#endif

	if (IS_PC98_ARCH) {
		PROGRAMS_MakeFile("PC98UTIL.COM",PC98UTIL_ProgramStart,"/BIN/");
		PROGRAMS_MakeFile("DBXBASIC.COM",DBXBASIC_ProgramStart,"/BIN/");
	}

#if !defined(OSFREE)
	PROGRAMS_MakeFile("CAPMOUSE.COM", CAPMOUSE_ProgramStart,"/SYSTEM/");
	PROGRAMS_MakeFile("LOADFIX.COM",LOADFIX_ProgramStart,"/DOS/");
	PROGRAMS_MakeFile("LABEL.COM", LABEL_ProgramStart,"/DOS/");
	PROGRAMS_MakeFile("TREE.COM", TREE_ProgramStart,"/DOS/");
	PROGRAMS_MakeFile("DELTREE.EXE",DELTREE_ProgramStart,"/DOS/");
	PROGRAMS_MakeFile("CHOICE.COM", CHOICE_ProgramStart,"/DOS/");
	PROGRAMS_MakeFile("AUTOTYPE.COM", AUTOTYPE_ProgramStart,"/BIN/");
# ifdef C_ICONV
	PROGRAMS_MakeFile("UTF8.COM", UTF8_ProgramStart,"/BIN/");
	PROGRAMS_MakeFile("UTF16.COM", UTF16_ProgramStart,"/BIN/");
# endif
	PROGRAMS_MakeFile("MIXER.COM",MIXER_ProgramStart,"/SYSTEM/");
	PROGRAMS_MakeFile("SERIAL.COM", SERIAL_ProgramStart,"/SYSTEM/");
	PROGRAMS_MakeFile("PARALLEL.COM", PARALLEL_ProgramStart,"/SYSTEM/");
	if (IS_DOSV)
		PROGRAMS_MakeFile("VTEXT.COM", VTEXT_ProgramStart,"/TEXTUTIL/");
#endif

#if !defined(OSFREE)
	VFILE_RegisterBuiltinFileBlob(bfb_EDLIN_EXE, "/DOS/");
	VFILE_RegisterBuiltinFileBlob(bfb_DEBUG_EXE, "/DOS/");
	VFILE_RegisterBuiltinFileBlob(bfb_MOVE_EXE, "/DOS/");
	VFILE_RegisterBuiltinFileBlob(bfb_FIND_EXE, "/DOS/");
	VFILE_RegisterBuiltinFileBlob(bfb_FCBS_COM, "/DOS/");
	VFILE_RegisterBuiltinFileBlob(bfb_FILES_COM, "/DOS/");
	VFILE_RegisterBuiltinFileBlob(bfb_LASTDRIV_COM, "/DOS/");
	VFILE_RegisterBuiltinFileBlob(bfb_REPLACE_EXE, "/DOS/");
	VFILE_RegisterBuiltinFileBlob(bfb_SORT_EXE, "/DOS/");
	VFILE_RegisterBuiltinFileBlob(bfb_XCOPY_EXE, "/DOS/");
	VFILE_RegisterBuiltinFileBlob(bfb_APPEND_EXE, "/DOS/");
	VFILE_RegisterBuiltinFileBlob(bfb_DEVICE_COM, "/DOS/");
	VFILE_RegisterBuiltinFileBlob(bfb_BUFFERS_COM, "/DOS/");
	VFILE_RegisterBuiltinFileBlob(bfb_CHKDSK_EXE, "/DOS/");
	VFILE_RegisterBuiltinFileBlob(bfb_COMP_COM, "/DOS/");
	VFILE_RegisterBuiltinFileBlob(bfb_FC_EXE, "/DOS/");
# if C_IPX
	if (addipx) PROGRAMS_MakeFile("IPXNET.COM",IPXNET_ProgramStart,"/SYSTEM/");
# endif
	if (addovl) VFILE_RegisterBuiltinFileBlob(bfb_GLIDE2X_OVL, "/SYSTEM/");
#endif

	if (addne2k) {
#if !defined(OSFREE)
		if (NE2K_HasDOSDriver()) VFILE_RegisterBuiltinFileBlob(bfb_NE2000_COM, "/SYSTEM/");
#endif
#if defined(C_SDL_NET) || defined(C_SDL2_NET)
		PROGRAMS_MakeFile("ETHNET.COM",ETHNET_ProgramStart,"/SYSTEM/");
#if !defined(OSFREE)
		if (NDIS_IsActive()) PROGRAMS_MakeFile("NETBIND.COM",NETBIND_ProgramStart,"/SYSTEM/");
#endif
#endif
	}

	/* These are IBM PC/XT/AT ONLY. They will not work in PC-98 mode. */
	if (!IS_PC98_ARCH) {
#if !defined(OSFREE)
		VFILE_RegisterBuiltinFileBlob(bfb_SYS_COM, "/DOS/"); /* may rely on INT 13h or IBM PC specific functions and layout */
		VFILE_RegisterBuiltinFileBlob(bfb_FORMAT_EXE, "/DOS/"); /* does not work in PC-98 mode */
		VFILE_RegisterBuiltinFileBlob(bfb_DEFRAG_EXE, "/DOS/"); /* relies on IBM PC CGA/EGA/VGA alphanumeric display memory */
		VFILE_RegisterBuiltinFileBlob(bfb_FDISK_EXE, "/BIN/"); /* relies on IBM PC INT 13h */
		VFILE_RegisterBuiltinFileBlob(bfb_HEXMEM16_EXE, "/DEBUG/");
		VFILE_RegisterBuiltinFileBlob(bfb_HEXMEM32_EXE, "/DEBUG/");
		VFILE_RegisterBuiltinFileBlob(bfb_DOSIDLE_EXE, "/BIN/");
		VFILE_RegisterBuiltinFileBlob(bfb_DOS32A_EXE, "/BIN/");
		VFILE_RegisterBuiltinFileBlob(bfb_DOS4GW_EXE, "/BIN/");
		VFILE_RegisterBuiltinFileBlob(bfb_CDPLAY_EXE, "/BIN/");
		VFILE_RegisterBuiltinFileBlob(bfb_CDPLAY_TXT, "/BIN/");
		VFILE_RegisterBuiltinFileBlob(bfb_CDPLAY_ZIP, "/BIN/");
		VFILE_RegisterBuiltinFileBlob(bfb_DOSMID_EXE, "/BIN/");
		VFILE_RegisterBuiltinFileBlob(bfb_MPXPLAY_EXE, "/BIN/");
		VFILE_RegisterBuiltinFileBlob(bfb_ZIP_EXE, "/BIN/");
		VFILE_RegisterBuiltinFileBlob(bfb_UNZIP_EXE, "/BIN/");
		VFILE_RegisterBuiltinFileBlob(bfb_EMSMAGIC_COM, "/BIN/");
		VFILE_RegisterBuiltinFileBlob(bfb_DISKCOPY_EXE, "/DOS/");
		VFILE_RegisterBuiltinFileBlob(bfb_CWSDPMI_EXE, "/BIN/");
		VFILE_RegisterBuiltinFileBlob(bfb_PRINT_COM, "/DOS/");

		/* It appears the latest EDIT.COM requires a 386, and it does not bother
		 * to detect if the CPU is a 386. If you run this program for 286 and lower
		 * you get a crash. */
		if (CPU_ArchitectureType >= CPU_ARCHTYPE_386)
			VFILE_RegisterBuiltinFileBlob(bfb_EDIT_COM, "/DOS/");

		VFILE_RegisterBuiltinFileBlob(bfb_LICENSE_TXT, "/4DOS/");
		VFILE_RegisterBuiltinFileBlob(bfb_EXAMPLES_BTM, "/4DOS/");
		VFILE_RegisterBuiltinFileBlob(bfb_BATCOMP_EXE, "/4DOS/");
		VFILE_RegisterBuiltinFileBlob(bfb_OPTION_EXE, "/4DOS/");
		VFILE_RegisterBuiltinFileBlob(bfb_4HELP_EXE, "/4DOS/");
		VFILE_RegisterBuiltinFileBlob(bfb_4DOS_HLP, "/4DOS/");
		VFILE_RegisterBuiltinFileBlob(bfb_4DOS_COM, "/4DOS/");
#endif
	}
#if !defined(OSFREE)
	if (prepared) VFILE_Register("4DOS.INI",(uint8_t *)i4dos_data,(uint32_t)strlen(i4dos_data), "/4DOS/");
#endif

#if !defined(OSFREE)
	if (IS_VGA_ARCH) {
		VFILE_RegisterBuiltinFileBlob(bfb_VGA_COM, "/TEXTUTIL/");
		VFILE_RegisterBuiltinFileBlob(bfb_EGA_COM, "/TEXTUTIL/");
		VFILE_RegisterBuiltinFileBlob(bfb_CLR_COM, "/TEXTUTIL/");
		VFILE_RegisterBuiltinFileBlob(bfb_CGA_COM, "/TEXTUTIL/");
		VFILE_RegisterBuiltinFileBlob(bfb_50_COM, "/TEXTUTIL/");
		VFILE_RegisterBuiltinFileBlob(bfb_28_COM, "/TEXTUTIL/");
	} else if (IS_EGA_ARCH)
		VFILE_RegisterBuiltinFileBlob(bfb_28_COM_ega, "/TEXTUTIL/");
#endif

#if !defined(OSFREE)
	if (IS_VGA_ARCH)
		VFILE_RegisterBuiltinFileBlob(bfb_25_COM, "/TEXTUTIL/");
	else if (IS_EGA_ARCH)
		VFILE_RegisterBuiltinFileBlob(bfb_25_COM_ega, "/TEXTUTIL/");
	else if (!IS_PC98_ARCH)
		VFILE_RegisterBuiltinFileBlob(bfb_25_COM_other, "/TEXTUTIL/");
#endif

#if !defined(OSFREE)
	/* MEM.COM is not compatible with PC-98 and/or 8086 emulation */
	if(!IS_PC98_ARCH && CPU_ArchitectureType >= CPU_ARCHTYPE_80186)
		VFILE_RegisterBuiltinFileBlob(bfb_MEM_EXE, "/DOS/");
	else if(IS_PC98_ARCH || CPU_ArchitectureType < CPU_ARCHTYPE_80186)
		VFILE_RegisterBuiltinFileBlob(bfb_MEM_EXE_PC98, "/DOS/");
#endif

	/* DSXMENU.EXE */
	if(IS_PC98_ARCH) {
		VFILE_RegisterBuiltinFileBlob(bfb_DSXMENU_EXE_PC98, "/BIN/");
#if !defined(OSFREE)
		VFILE_RegisterBuiltinFileBlob(bfb_CWSDPMI_PC98_EXE, "/BIN/");
#endif
	}
	else {
		VFILE_RegisterBuiltinFileBlob(bfb_DSXMENU_EXE_PC, "/BIN/");
#if !defined(OSFREE)
		VFILE_RegisterBuiltinFileBlob(bfb_SHUTDOWN_COM, "/BIN/");
#endif
	}

#if !defined(OSFREE)
	VFILE_RegisterBuiltinFileBlob(bfb_EVAL_EXE, "/BIN/");
	if(!IS_PC98_ARCH)
		VFILE_RegisterBuiltinFileBlob(bfb_EVAL_HLP, "/BIN/");

	VFILE_RegisterBuiltinFileBlob(bfb_EGA18_CPI, "/CPI/");
	VFILE_RegisterBuiltinFileBlob(bfb_EGA17_CPX, "/CPI/");
	VFILE_RegisterBuiltinFileBlob(bfb_EGA16_CPX, "/CPI/");
	VFILE_RegisterBuiltinFileBlob(bfb_EGA15_CPX, "/CPI/");
	VFILE_RegisterBuiltinFileBlob(bfb_EGA14_CPX, "/CPI/");
	VFILE_RegisterBuiltinFileBlob(bfb_EGA13_CPX, "/CPI/");
	VFILE_RegisterBuiltinFileBlob(bfb_EGA12_CPX, "/CPI/");
	VFILE_RegisterBuiltinFileBlob(bfb_EGA11_CPX, "/CPI/");
	VFILE_RegisterBuiltinFileBlob(bfb_EGA10_CPX, "/CPI/");
	VFILE_RegisterBuiltinFileBlob(bfb_EGA9_CPX, "/CPI/");
	VFILE_RegisterBuiltinFileBlob(bfb_EGA8_CPX, "/CPI/");
	VFILE_RegisterBuiltinFileBlob(bfb_EGA7_CPX, "/CPI/");
	VFILE_RegisterBuiltinFileBlob(bfb_EGA6_CPX, "/CPI/");
	VFILE_RegisterBuiltinFileBlob(bfb_EGA5_CPX, "/CPI/");
	VFILE_RegisterBuiltinFileBlob(bfb_EGA4_CPX, "/CPI/");
	VFILE_RegisterBuiltinFileBlob(bfb_EGA3_CPX, "/CPI/");
	VFILE_RegisterBuiltinFileBlob(bfb_EGA2_CPX, "/CPI/");
	VFILE_RegisterBuiltinFileBlob(bfb_EGA_CPX, "/CPI/");

	VFILE_RegisterBuiltinFileBlob(bfb_IPSMAKE_EXE, "/PATCHING/");
	VFILE_RegisterBuiltinFileBlob(bfb_IPSPATCH_EXE, "/PATCHING/");
#endif
}

#if WIN32
void Add_Existing_Drive_Directories()
{
    for(auto drive = 'C'; drive < 'Y'; drive++)
    {
        auto name = std::string("drive");
        auto path = std::string(".");

        name += drive;
        path += CROSS_FILESPLIT;
        path += name;

        getdrivezpath(path, name);

        if (path.empty())
            continue;

        LOG_MSG("Mounting directory 'drive%c' found in DOSBox-X directory as drive %c.\n", static_cast<char>(drive + 32), drive);

        MountHelper(drive, path.c_str(), "LOCAL");
    }
}
#endif

void DOS_SetupPrograms(void) {
    /*Add Messages */

    MSG_Add("PROGRAM_MOUSE_INSTALL","Installed at PS/2 port.\n");
    MSG_Add("PROGRAM_MOUSE_VERTICAL","Reverse Y-axis enabled.\n");
    MSG_Add("PROGRAM_MOUSE_VERTICAL_BACK","Reverse Y-axis disabled.\n");
    MSG_Add("PROGRAM_MOUSE_UNINSTALL","Driver successfully unloaded...\n");
    MSG_Add("PROGRAM_MOUSE_ERROR","Already installed at PS/2 port.\n");
    MSG_Add("PROGRAM_MOUSE_NOINSTALLED","Driver is not installed.\n");
    MSG_Add("PROGRAM_MOUSE_HELP","Turns on/off mouse.\n\nMOUSE [/?] [/U] [/V]\n  /U: Uninstall\n  /V: Reverse Y-axis\n");
    MSG_Add("PROGRAM_MOUNT_CDROMS_FOUND","CDROMs found: %d\n");
    MSG_Add("PROGRAM_MOUNT_STATUS_FORMAT","%-5s  %-58s %-12s\n");
    MSG_Add("PROGRAM_MOUNT_STATUS_ELTORITO", "Drive %c is mounted as El Torito floppy drive\n");
    MSG_Add("PROGRAM_MOUNT_STATUS_RAMDRIVE", "Drive %c is mounted as RAM drive\n");
    MSG_Add("PROGRAM_MOUNT_STATUS_2","Drive %c is mounted as %s\n");
    MSG_Add("PROGRAM_MOUNT_STATUS_1","The currently mounted drives are:\n");
    MSG_Add("PROGRAM_MOUNT_NOT_FORMATTED","Drive not formatted. Format it before accessing the drive.\n");
    MSG_Add("PROGRAM_MOUNT_UNSUPPORTED_EXT","Unsupported extension %s: Mounted as raw IMG image.\n");
    MSG_Add("PROGRAM_IMGMOUNT_STATUS_FORMAT","%-5s  %-47s  %-12s  %s\n");
    MSG_Add("PROGRAM_IMGMOUNT_STATUS_NUMBER_FORMAT","%-12s  %-40s  %-12s  %s\n");
    MSG_Add("PROGRAM_IMGMOUNT_STATUS_2","The currently mounted drive numbers are:\n");
    MSG_Add("PROGRAM_IMGMOUNT_STATUS_1","The currently mounted FAT/ISO drives are:\n");
    MSG_Add("PROGRAM_IMGMOUNT_STATUS_NONE","No drive available\n");
    MSG_Add("PROGRAM_IMGSWAP_STATUS","Drives currently available for swapping are:\n");
    MSG_Add("PROGRAM_IMGSWAP_ERROR","Position must be between 1 and %d for this drive.\n");
    MSG_Add("PROGRAM_MOUNT_ERROR_1","Directory %s does not exist.\n");
    MSG_Add("PROGRAM_MOUNT_ERROR_2","%s is not a directory\n");
    MSG_Add("PROGRAM_MOUNT_ERROR_TOO_LONG","The path %s is too long to mount.\n");
    MSG_Add("PROGRAM_MOUNT_IMGMOUNT","To mount image files, use the \033[34;1mIMGMOUNT\033[0m command, not the \033[34;1mMOUNT\033[0m command.\n");
    MSG_Add("PROGRAM_MOUNT_ILL_TYPE","Illegal type %s\n");
    MSG_Add("PROGRAM_MOUNT_ALREADY_MOUNTED","Drive %c already mounted with %s\n");
    MSG_Add("PROGRAM_MOUNT_USAGE",
        "Mounts directories or drives in the host system as DOSBox-X drives.\n"
        "Usage: \033[34;1m\033[32;1mMOUNT\033[0m \033[37;1mdrive\033[0m \033[36;1mlocal_directory\033[0m [option]\033[0m\n"
        " \033[37;1mdrive\033[0m            Drive letter where the directory or drive will be mounted.\n"
        " \033[36;1mlocal_directory\033[0m  Local directory or drive in the host system to be mounted.\n"
        " [option]         Option(s) for mounting. The following options are accepted:\n"
        " -t               Specify the drive type the mounted drive to behave as.\n"
        "                  Supported drive type: dir, floppy, cdrom, overlay\n"
        " (Note that 'overlay' redirects writes for mounted drive to another directory)\n"
        " -label [name]    Set the volume label name of the drive (all upper case).\n"
        " -nl              Use next available drive letter if the drive is mounted.\n"
        " -ro              Mount the drive in read-only mode.\n"
        " -pr              Specify the path is relative to the config file location.\n"
        " -cd              Generate a list of local CD drive's \"drive #\" values.\n"
        " -usecd [drive #] For direct hardware emulation such as audio playback.\n"
        " -ioctl           Use lowest level hardware access (following -usecd option).\n"
        " -aspi            Use the installed ASPI layer (following -usecd option).\n"
        " -freesize [size] Specify the free disk space of drive in MB (KB for floppies).\n"
        " -nocachedir      Enable real-time update and do not cache the drive.\n"
        " -z drive         Move virtual drive Z: to a different letter.\n"
        " -o               Report the drive as: local, remote.\n"
        " -q               Quiet mode (no message output).\n"
        " -u               Unmount the drive.\n"
        " \033[32;1m-examples        Show some usage examples.\033[0m\n"
        "Type MOUNT with no parameters to display a list of mounted drives.");
    MSG_Add("PROGRAM_MOUNT_EXAMPLE",
        "A basic example of MOUNT command:\n\n"
        "\033[32;1mMOUNT c %s\033[0m\n\n"
        "This makes the directory %s act as the C: drive inside DOSBox-X.\n"
        "The directory has to exist in the host system. If the directory contains\n"
        "space(s), be sure to properly quote the directory with double quotes,\n"
        "e.g. %s\n\n"
        "Some other usage examples of MOUNT:\n\n"
#if defined (WIN32) || defined(OS2)
        "\033[32;1mMOUNT\033[0m                             - list all mounted drives\n"
        "\033[32;1mMOUNT -cd\033[0m                         - list all local CD drives\n"
#else
        "\033[32;1mMOUNT\033[0m                            - list all mounted drives\n"
        "\033[32;1mMOUNT -cd\033[0m                        - list all local CD drives\n"
#endif
        "\033[32;1mMOUNT d %s\033[0m            - mount the D: drive to the directory\n"
        "\033[32;1mMOUNT c %s -t cdrom\033[0m      - mount the C: drive as a CD-ROM drive\n"
        "\033[32;1mMOUNT c %s -ro\033[0m           - mount the C: drive in read-only mode\n"
        "\033[32;1mMOUNT c %s -label TEST\033[0m   - mount the C: drive with the label TEST\n"
        "\033[32;1mMOUNT c %s -nocachedir \033[0m  - mount C: without caching the drive\n"
        "\033[32;1mMOUNT c %s -freesize 128\033[0m - mount C: with 128MB free disk space\n"
        "\033[32;1mMOUNT c %s -u\033[0m            - force mount C: drive even if it's mounted\n"
        "\033[32;1mMOUNT c %s -t overlay\033[0m  - mount C: with overlay directory on top\n"
#if defined (WIN32) || defined(OS2)
        "\033[32;1mMOUNT c -u\033[0m                        - unmount the C: drive\n"
#else
        "\033[32;1mMOUNT c -u\033[0m                       - unmount the C: drive\n"
#endif
        );
    MSG_Add("PROGRAM_MOUNT_UMOUNT_NOT_MOUNTED","Drive %c is not mounted.\n");
    MSG_Add("PROGRAM_MOUNT_UMOUNT_SUCCESS","Drive %c has successfully been removed.\n");
    MSG_Add("PROGRAM_MOUNT_UMOUNT_NUMBER_SUCCESS","Drive number %c has successfully been removed.\n");
    MSG_Add("PROGRAM_MOUNT_UMOUNT_NO_VIRTUAL","Virtual Drives can not be unMOUNTed.\n");
    MSG_Add("PROGRAM_MOUNT_WARNING_WIN","Warning: Mounting C:\\ is not recommended.\n");
    MSG_Add("PROGRAM_MOUNT_WARNING_OTHER","Warning: Mounting / is not recommended.\n");
	MSG_Add("PROGRAM_MOUNT_PHYSFS_ERROR","Failed to mount the PhysFS drive with the archive file.\n");
	MSG_Add("PROGRAM_MOUNT_OVERLAY_NO_BASE","Please MOUNT a normal directory first before adding an overlay on top.\n");
	MSG_Add("PROGRAM_MOUNT_OVERLAY_INCOMPAT_BASE","The overlay is NOT compatible with the drive that is specified.\n");
	MSG_Add("PROGRAM_MOUNT_OVERLAY_MIXED_BASE","The overlay needs to be specified using the same addressing as the underlying drive. No mixing of relative and absolute paths.");
	MSG_Add("PROGRAM_MOUNT_OVERLAY_SAME_AS_BASE","The overlay directory can not be the same as underlying drive.\n");
	MSG_Add("PROGRAM_MOUNT_OVERLAY_ERROR","An error occurred when trying to create an overlay drive.\n");
	MSG_Add("PROGRAM_MOUNT_OVERLAY_STATUS","Overlay %s on drive %c mounted.\n");
    MSG_Add("PROGRAM_MOUNT_OVERLAY_REPLACE", "Existing overlay has been replaced with new overlay.\n");

    MSG_Add("PROGRAM_LOADFIX_ALLOC","%d kb allocated.\n");
    MSG_Add("PROGRAM_LOADFIX_DEALLOC","%d kb freed.\n");
    MSG_Add("PROGRAM_LOADFIX_DEALLOCALL","Used memory freed.\n");
    MSG_Add("PROGRAM_LOADFIX_ERROR","Memory allocation error.\n");
    MSG_Add("PROGRAM_LOADFIX_EMS_FREE","EMS handle %u: unable to free\n");
    MSG_Add("PROGRAM_LOADFIX_XMS_FREE","XMS handle %u: unable to free\n");
    MSG_Add("PROGRAM_LOADFIX_EMS_ALLOC","EMS block allocated (%uKB)\n");
    MSG_Add("PROGRAM_LOADFIX_EMS_ALLOCERROR","Unable to allocate EMS block\n");
    MSG_Add("PROGRAM_LOADFIX_NOEMS","EMS not active\n");
    MSG_Add("PROGRAM_LOADFIX_XMS_ALLOC","XMS block allocated (%uKB)\n");
    MSG_Add("PROGRAM_LOADFIX_XMS_ALLOCERROR","Unable to allocate XMS block\n");
    MSG_Add("PROGRAM_LOADFIX_NOXMS","XMS not active\n");
    MSG_Add("PROGRAM_LOADFIX_NOALLOC","Lowest MCB is above 64KB, nothing allocated\n");

    MSG_Add("PROGRAM_LOADFIX_HELP",
        "Loads a program above the first 64 KB memory by reducing the available memory.\n\n"
        "LOADFIX [-xms] [-ems] [-{ram}] [{program}] [{options}]\n"
        "LOADFIX -f [-xms] [-ems]\n\n"
        "  -xms        Allocates memory from XMS rather than conventional memory\n"
        "  -ems        Allocates memory from EMS rather than conventional memory\n"
        "  -{ram}      Specifies the amount of memory to allocate in KB\n"
        "              Defaults to 64KB for conventional memory; 1MB for XMS/EMS memory\n"
        "  -a          Auto allocates enough memory to fill the lowest 64KB memory\n"
        "  -f (or -d)  Frees previously allocated memory\n"
        "  {program}   Runs the specified program\n"
        "  {options}   Program options (if any)\n\n"
        "Examples:\n"
        "  \033[32;1mLOADFIX game.exe\033[0m     Allocates 64KB of conventional memory and runs game.exe\n"
        "  \033[32;1mLOADFIX -a\033[0m           Auto-allocates enough memory conventional memory\n"
        "  \033[32;1mLOADFIX -128\033[0m         Allocates 128KB of conventional memory\n"
        "  \033[32;1mLOADFIX -xms\033[0m         Allocates 1MB of XMS memory\n"
        "  \033[32;1mLOADFIX -f\033[0m           Frees allocated conventional memory\n");

    MSG_Add("MSCDEX_SUCCESS","MSCDEX installed.\n");
    MSG_Add("MSCDEX_ERROR_MULTIPLE_CDROMS","MSCDEX: Failure: Drive-letters of multiple CD-ROM drives have to be continuous.\n");
    MSG_Add("MSCDEX_ERROR_NOT_SUPPORTED","MSCDEX: Failure: Not yet supported.\n");
    MSG_Add("MSCDEX_ERROR_PATH","MSCDEX: Specified location is not a CD-ROM drive.\n");
    MSG_Add("MSCDEX_ERROR_OPEN","MSCDEX: Failure: Invalid file or unable to open.\n");
    MSG_Add("MSCDEX_TOO_MANY_DRIVES","MSCDEX: Failure: Too many CD-ROM drives (max: 5). MSCDEX Installation failed.\n");
    MSG_Add("MSCDEX_LIMITED_SUPPORT","MSCDEX: Mounted subdirectory: limited support.\n");
    MSG_Add("MSCDEX_INVALID_FILEFORMAT","MSCDEX: Failure: File is either no ISO/CUE image or contains errors.\n");
    MSG_Add("MSCDEX_UNKNOWN_ERROR","MSCDEX: Failure: Unknown error.\n");

    MSG_Add("PROGRAM_RESCAN_SUCCESS","Drive cache cleared.\n");
    MSG_Add("PROGRAM_RESCAN_HELP",
        "Rescans for changes on mounted drives made on the host by clearing caches.\n\n"
        "RESCAN [/A] [/Q]\n"
        "RESCAN [drive:] [/Q]\n\n"
        "  [/A]\t\tRescan all drives\n"
        "  [/Q]\t\tEnable quiet mode\n"
        "  [drive:]\tThe drive to rescan\n\n"
        "Type RESCAN with no parameters to rescan the current drive.\n");

    MSG_Add("PROGRAM_INTRO",
        "\033[2J\033[32;1mWelcome to DOSBox-X\033[0m, an open-source x86 emulator with sound and graphics.\n"
        "DOSBox-X creates a shell for you which looks just like the plain DOS.\n"
        "\n"
        "\033[31;1mDOSBox-X will stop/exit without a warning if an error occurred!\033[0m\n"
        "\n"
        "\n" );
    MSG_Add("PROGRAM_INTRO_MENU_UP", "DOSBox-X Introduction");
    MSG_Add("PROGRAM_INTRO_MENU_BASIC","Basic mount");
    MSG_Add("PROGRAM_INTRO_MENU_CDROM","CD-ROM support");
    MSG_Add("PROGRAM_INTRO_MENU_USAGE","Usage");
    MSG_Add("PROGRAM_INTRO_MENU_INFO","Information");
    MSG_Add("PROGRAM_INTRO_MENU_QUIT","Quit");
    MSG_Add("PROGRAM_INTRO_MENU_BASIC_HELP","\n\033[1m   \033[1m\033[KMOUNT allows you to connect real hardware to DOSBox-X's emulated PC.\033[0m\n");
    MSG_Add("PROGRAM_INTRO_MENU_CDROM_HELP","\n\033[1m   \033[1m\033[KTo mount your CD-ROM in DOSBox-X, you need to specify additional options\n   when mounting the CD-ROM.\033[0m\n");
    MSG_Add("PROGRAM_INTRO_MENU_USAGE_HELP","\n\033[1m   \033[1m\033[KAn overview of the command line options you can give to DOSBox-X.\033[0m\n");
    MSG_Add("PROGRAM_INTRO_MENU_INFO_HELP","\n\033[1m   \033[1m\033[KHow to get more information about DOSBox-X.\033[0m\n");
    MSG_Add("PROGRAM_INTRO_MENU_QUIT_HELP","\n\033[1m   \033[1m\033[KExit from Intro.\033[0m\n");
    MSG_Add("PROGRAM_INTRO_USAGE_TOP",
        "\033[2J\033[32;1mAn overview of the command line options you can give to DOSBox-X.\033[0m\n"
        "Windows users must open cmd.exe or edit the shortcut to DOSBox-X.exe for this.\n\n"
        "dosbox-x [name] [-exit] [-version] [-fastlaunch] [-fullscreen]\n"
        "         [-conf congfigfile] [-lang languagefile] [-machine machinetype]\n"
        "         [-startmapper] [-noautoexec] [-scaler scaler | -forcescaler scaler]\n"
        "         [-o options] [-c command] [-set <section property=value>]\n\n"
        );
    MSG_Add("PROGRAM_INTRO_USAGE_1",
        "\033[33;1m  name\033[0m\n"
        "\tIf name is a directory it will mount that as the C: drive.\n"
        "\tIf name is an executable it will mount the directory of name\n"
        "\tas the C: drive and execute name.\n\n"
        "\033[33;1m  -exit\033[0m\n"
        "\tDOSBox-X will close itself when the DOS application name ends.\n\n"
        "\033[33;1m  -version\033[0m\n"
        "\tOutputs version information and exit. Useful for frontends.\n\n"
        "\033[33;1m  -fastlaunch\033[0m\n"
        "\tEnables fast launch mode (skip BIOS logo and welcome banner).\n\n"
        "\033[33;1m  -fullscreen\033[0m\n"
        "\tStarts DOSBox-X in fullscreen mode.\n"
        );
    MSG_Add("PROGRAM_INTRO_USAGE_2",
        "\033[33;1m  -conf\033[0m configfile\n"
        "\tStart DOSBox-X with the options specified in configfile.\n"
        "\tSee the documentation for more details.\n\n"
        "\033[33;1m  -lang\033[0m languagefile\n"
        "\tStart DOSBox-X using the language specified in languagefile.\n\n"
        "\033[33;1m  -startmapper\033[0m\n"
        "\tEnter the keymapper directly on startup. Useful for people with\n"
        "\tkeyboard problems.\n\n"
        "\033[33;1m  -machine\033[0m machinetype\n"
        "\tSetup DOSBox-X to emulate a specific type of machine. Valid choices:\n"
        "\thercules, cga, cga_mono, mcga, mda, pcjr, tandy, ega, vga, vgaonly,\n"
        "\tpc98, vesa_nolfb, vesa_oldvbe, svga_paradise, svga_s3 (default).\n"
        "\tThe machinetype affects both the video card and available sound cards.\n"
        );
    MSG_Add("PROGRAM_INTRO_USAGE_3",
        "\033[33;1m  -noautoexec\033[0m\n"
        "\tSkips the [autoexec] section of the loaded configuration file.\n\n"
        "\033[33;1m  -o\033[0m options\n"
        "\tProvides command-line option(s) for \"name\" if an executable name is\n"
        "\tspecified. Multiple -o can be used for multiple executable names.\n\n"
        "\033[33;1m  -c\033[0m command\n"
        "\tRuns the specified command before running name. Multiple commands\n"
        "\tcan be specified. Each command should start with -c, though.\n"
        "\tA command can be: an Internal Program, a DOS command or an executable\n"
        "\ton a mounted drive.\n\n"
        "\033[33;1m  -set\033[0m <section property=value>\n"
        "\tSets the config option (overriding the config file). Multiple options\n"
        "\tcan be specified. Each option should start with -set, though.\n"
        );
    MSG_Add("PROGRAM_INTRO_INFO",
        "\033[32;1mInformation:\033[0m\n\n"
        "For information about basic mount, type \033[34;1mintro mount\033[0m\n"
        "For information about CD-ROM support, type \033[34;1mintro cdrom\033[0m\n"
        "For information about usage, type \033[34;1mintro usage\033[0m\n\n"
        "For the latest version of DOSBox-X, go to its homepage:\033[34;1m\n"
        "\n"
        "\033[34;1mhttps://dosbox-x.com/\033[0m or \033[34;1mhttp://dosbox-x.software\033[0m\n"
        "\n"
        "For more information about DOSBox-X, please take a look at its Wiki:\n"
        "\n"
        "\033[34;1mhttps://dosbox-x.com/wiki\033[0m\n"
        );
    MSG_Add("PROGRAM_INTRO_MOUNT_START",
        "\033[32;1mHere are some commands to get you started:\033[0m\n"
        "Before you can use the files located on your own filesystem,\n"
        "you have to mount the directory containing the files.\n"
        "\n"
        );
    MSG_Add("PROGRAM_INTRO_MOUNT_EXST_WINDOWS", "\033[32mmount c c:\\dosgames\\\033[37m will create a C drive with c:\\dosgames as contents.");
    MSG_Add("PROGRAM_INTRO_MOUNT_EXEN_WINDOWS", "c:\\dosgames\\\033[37m is an example. Replace it with your own games directory.  \033[37m ");
    MSG_Add("PROGRAM_INTRO_MOUNT_EXST_OTHER", "\033[32mmount c ~/dosgames\033[37m will create a C drive with ~/dosgames as contents.");
    MSG_Add("PROGRAM_INTRO_MOUNT_EXEN_OTHER", "\033[32m~/dosgames\033[37m is an example. Replace it with your own games directory.\033[37m  ");
    MSG_Add("PROGRAM_INTRO_MOUNT_END",
        "When the mount has successfully completed you can type \033[34;1mc:\033[0m to go to your freshly\n"
        "mounted C: drive. Typing \033[34;1mdir\033[0m there will show its contents."
        " \033[34;1mcd\033[0m will allow you to\n"
        "enter a directory (recognised by the \033[33;1m[]\033[0m in a directory listing).\n"
        "You can run programs/files which end with \033[31m.exe .bat\033[0m and \033[31m.com\033[0m.\n"
        );
    MSG_Add("PROGRAM_INTRO_CDROM",
        "\033[2J\033[32;1mHow to mount a Real/Virtual CD-ROM Drive in DOSBox-X:\033[0m\n"
        "DOSBox-X provides CD-ROM emulation on several levels.\n"
        "\n"
        "The \033[33mbasic\033[0m level works on all CD-ROM drives and normal directories.\n"
        "It installs MSCDEX and marks the files read-only.\n"
        "Usually this is enough for most games:\n"
        "\033[34;1mmount d \033[0;31mD:\\\033[34;1m -t cdrom\033[0m   or   \033[34;1mmount d C:\\example -t cdrom\033[0m\n"
        "If it doesn't work you might have to tell DOSBox-X the label of the CD-ROM:\n"
        "\033[34;1mmount d C:\\example -t cdrom -label CDLABEL\033[0m\n"
        "\n"
        "The \033[33mnext\033[0m level adds some low-level support.\n"
        "Therefore only works on CD-ROM drives:\n"
        "\033[34;1mmount d \033[0;31mD:\\\033[34;1m -t cdrom -usecd \033[33m0\033[0m\n"
        "\n"
        "The \033[33mlast\033[0m level of support depends on your Operating System:\n"
        "For \033[1mWindows 2000\033[0m, \033[1mWindows XP\033[0m and \033[1mLinux\033[0m:\n"
        "\033[34;1mmount d \033[0;31mD:\\\033[34;1m -t cdrom -usecd \033[33m0 \033[34m-ioctl\033[0m\n"
        "For \033[1mWindows 9x\033[0m with a ASPI layer installed:\n"
        "\033[34;1mmount d \033[0;31mD:\\\033[34;1m -t cdrom -usecd \033[33m0 \033[34m-aspi\033[0m\n"
        "\n"
        "Replace \033[0;31mD:\\\033[0m with the location of your CD-ROM.\n"
        "Replace the \033[33;1m0\033[0m in \033[34;1m-usecd \033[33m0\033[0m with the number reported for your CD-ROM if you type:\n"
        "\033[34;1mmount -cd\033[0m\n"
        );
    MSG_Add("PROGRAM_BOOT_NOT_EXIST","Bootdisk file does not exist.  Failing.\n");
    MSG_Add("PROGRAM_BOOT_NOT_OPEN","Cannot open bootdisk file.  Failing.\n");
    MSG_Add("PROGRAM_BOOT_WRITE_PROTECTED","Image file is read-only! Boot in write-protected mode.\n");
    MSG_Add("PROGRAM_BOOT_PRINT_ERROR", "Boots DOSBox-X from a floppy / PCjr cartridge or hard disk image.\n\n"
        "\033[34;1mBOOT [driveletter:|drivenumber] [-convertfat|-convertfatro|-noconvertfat]\033[0m\n"
        "\033[34;1mBOOT floppyimg1.img [floppyimg2.img ...] [-E <command>]\033[0m\n"
        "\033[34;1mBOOT harddrive.img\033[0m\n\n"
        "  driveletter      A: for floppy, C: or D: for hard drive.\n"
        "  drivenumber      0 for floppy, 2 or 3 for hard drive.\n"
        "  (The drive must already be mounted by the \033[34;1mIMGMOUNT\033[0m command.)\n"
        "  floppyimg.img    Specify one or more floppy / PCjr images to boot.\n"
        "                   Multiple images create a swap list for drive A:.\n"
        "  harddrive.img    Specify a single hard disk image to boot from drive C:.\n"
        "  Add a leading colon (:) to treat the image as write-protected.\n\n"
        "  [-E <command>]   Specify a command string for PCjr cartridge images.\n"
        "  [-L driveletter] Ignored option, accepted only for compatibility.\n"
        "  [-auto-floppy][-auto-cdrom] Mount an empty floppy/CD image if not mounted.\n\n"
        "Examples:\n"
        "\033[32;1mBOOT A:\033[0m       Boot from drive A: if it is mounted and bootable.\n"
        "\033[32;1mBOOT disk1.img disk2.img\033[0m Boot from floppy images using a swap list on drive A:.\n"
        "\033[32;1mBOOT :DOS.IMG\033[0m Boot from floppy image DOS.IMG in write-protected mode.\n"
    );
    MSG_Add("PROGRAM_BOOT_UNABLE","Unable to boot off of drive %c.\n");
    MSG_Add("PROGRAM_BOOT_IMAGE_MOUNTED", "Floppy image(s) already mounted.\n");
    MSG_Add("PROGRAM_BOOT_IMAGE_OPEN","Opening image file: %s\n");
    MSG_Add("PROGRAM_BOOT_IMAGE_NOT_OPEN","Cannot open %s\n");
    MSG_Add("PROGRAM_BOOT_CART_WO_PCJR","PCjr cartridge found, but machine is not PCjr");
    MSG_Add("PROGRAM_BOOT_CART_LIST_CMDS","Available PCjr cartridge commandos:%s");
    MSG_Add("PROGRAM_BOOT_CART_NO_CMDS", "No PCjr cartridge commandos found");
    MSG_Add("PROGRAM_BOOT_BOOTING", "Booting from drive ");
    MSG_Add("PROGRAM_BOOT_UNSUPPORTED", "Unsupported boot mode");
    MSG_Add("PROGRAM_BOOT_SWAP_ALREADY","Multiple disk images specified and another drive is already connected to the swap list");
    MSG_Add("PROGRAM_BOOT_NOT_SPECIFIED","No images specified");
    MSG_Add("PROGRAM_BOOT_IS_PC88","The D88 image appears to target PC-88 and cannot be booted.\nPC-88 disks boot with machine=pc98 and cputype=v20.\n");
    MSG_Add("PROGRAM_BOOT_PC88_ROM","The file with the ROMs of a PC-8801 cannot be used: \"pc-88 rom\" in the [pc98]\nsection has to be the path of a file of 112KB, or empty for the built-in ROMs.\n");
    MSG_Add("PROGRAM_BOOT_PC88","Booting PC-88 disk from drive %c...\n");
    MSG_Add("PROGRAM_BOOT_BPS_TOOLARGE","Bytes/sector too large");
    MSG_Add("PROGRAM_BOOT_DRIVE_READERROR","Error reading drive");
    MSG_Add("PROGRAM_BOOT_UNKNOWN_BOOTHAX","Unknown boothax mode");
    MSG_Add("PROGRAM_BOOT_SPECIFY_FILE","Must specify BIOS image to boot\n");
    MSG_Add("PROGRAM_BOOT_BIOS_OPEN_ERROR","Unable to open BIOS image\n");

    MSG_Add("PROGRAM_LOADROM_HELP","Loads the specified ROM image file for video BIOS or IBM BASIC.\n\nLOADROM ROM_file\n");
    MSG_Add("PROGRAM_LOADROM_HELP","Must specify ROM file to load.\n");
    MSG_Add("PROGRAM_LOADROM_SPECIFY_FILE","Must specify ROM file to load.\n");
    MSG_Add("PROGRAM_LOADROM_CANT_OPEN","ROM file not accessible.\n");
    MSG_Add("PROGRAM_LOADROM_TOO_LARGE","ROM file too large.\n");
    MSG_Add("PROGRAM_LOADROM_INCOMPATIBLE","Video BIOS not supported by machine type.\n");
    MSG_Add("PROGRAM_LOADROM_UNRECOGNIZED","ROM file not recognized.\n");
    MSG_Add("PROGRAM_LOADROM_BASIC_LOADED","BASIC ROM loaded.\n");
    MSG_Add("PROGRAM_BIOSTEST_HELP","Boots into a BIOS image for running CPU tester BIOS.\n\nBIOSTEST image_file\n");
    MSG_Add("PROGRAM_BIOSTEST_SPECIFY_FILE","Must specify BIOS file to load.\n");
    MSG_Add("PROGRAM_BIOSTEST_OPEN_ERROR","Can't open a file\n");
    MSG_Add("PROGRAM_BIOSTEST_TOO_LARGE", "BIOS File too large");
    MSG_Add("VHD_ERROR_OPENING", "Could not open the specified VHD file.\n");
    MSG_Add("VHD_INVALID_DATA", "The specified VHD file is corrupt and cannot be opened.\n");
    MSG_Add("VHD_UNSUPPORTED_TYPE", "The specified VHD file is of an unsupported type.\n");
    MSG_Add("VHD_ERROR_OPENING_PARENT", "The parent of the specified VHD file could not be found.\n");
    MSG_Add("VHD_PARENT_INVALID_DATA", "The parent of the specified VHD file is corrupt and cannot be opened.\n");
    MSG_Add("VHD_PARENT_UNSUPPORTED_TYPE", "The parent of the specified VHD file is of an unsupported type.\n");
    MSG_Add("VHD_PARENT_INVALID_MATCH", "The parent of the specified VHD file does not contain the expected identifier.\n");
    MSG_Add("VHD_PARENT_INVALID_DATE", "The parent of the specified VHD file has been changed and cannot be loaded.\n");

    MSG_Add("PROGRAM_IMGMOUNT_SPECIFY_DRIVE","Must specify drive letter to mount image at.\n");
    MSG_Add("PROGRAM_IMGMOUNT_SPECIFY2","Must specify drive number (0 to %d) to mount image at (0,1=fda,fdb;2,3=hda,hdb).\n");
    /*MSG_Add("PROGRAM_IMGMOUNT_SPECIFY_GEOMETRY",
        "For \033[33mCD-ROM\033[0m images:   \033[34;1mIMGMOUNT drive-letter location-of-image -t iso\033[0m\n"
        "\n"
        "For \033[33mhardrive\033[0m images: Must specify drive geometry for hard drives:\n"
        "bytes_per_sector, sectors_per_cylinder, heads_per_cylinder, cylinder_count.\n"
        "\033[34;1mIMGMOUNT drive-letter location-of-image -size bps,spc,hpc,cyl\033[0m\n");*/
    MSG_Add("PROGRAM_IMGMOUNT_INVALID_IMAGE","Could not load image file.\n"
        "Check that the path is correct and the image is accessible.\n");
    MSG_Add("PROGRAM_IMGMOUNT_INVALID_GEOMETRY","Could not extract drive geometry from image.\n"
        "Use parameter -size bps,spc,hpc,cyl to specify the geometry.\n");
    MSG_Add("PROGRAM_IMGMOUNT_AUTODET_VALUES","Image geometry auto detection: -size %u,%u,%u,%u\n");
    MSG_Add("PROGRAM_IMGMOUNT_TYPE_UNSUPPORTED","Type \"%s\" is unsupported. Specify \"hdd\" or \"floppy\" or \"iso\".\n");
    MSG_Add("PROGRAM_IMGMOUNT_FORMAT_UNSUPPORTED","Format \"%s\" is unsupported. Specify \"fat\" or \"iso\" or \"none\".\n");
    MSG_Add("PROGRAM_IMGMOUNT_SPECIFY_FILE","Must specify image file(s) to mount.\n");
    MSG_Add("PROGRAM_IMGMOUNT_FILE_NOT_FOUND","Image file not found.\n");
    MSG_Add("PROGRAM_IMGMOUNT_DEFAULT_NOT_FOUND","Image file not found: IMGMAKE.IMG.\n");
    MSG_Add("PROGRAM_IMGMOUNT_MOUNT","To mount directories, use the \033[34;1mMOUNT\033[0m command, not the \033[34;1mIMGMOUNT\033[0m command.\n");
    MSG_Add("PROGRAM_IMGMOUNT_ALREADY_MOUNTED","Drive already mounted at that letter.\n");
    MSG_Add("PROGRAM_IMGMOUNT_SCSI_TYPES","Only CD-ROM and hard disk images can be attached to the SCSI host adapter.\n");
    MSG_Add("PROGRAM_IMGMOUNT_SCSI_HDD_DRIVE","A hard disk on the SCSI host adapter needs a drive letter or number too: IMGMOUNT 2 image -fs none -scsi 0\n");
    MSG_Add("PROGRAM_IMGMOUNT_SCSI_NO_ADAPTER","There is no SCSI host adapter. Set the type in the [scsi] section of the configuration.\n");
    MSG_Add("PROGRAM_IMGMOUNT_SCSI_BAD_ID","The SCSI ID of a drive is 0 to 6 (the host adapter has ID 7).\n");
    MSG_Add("PROGRAM_IMGMOUNT_SCSI_ID_USED","SCSI ID %u is in use already.\n");
    MSG_Add("PROGRAM_IMGMOUNT_SATA_TYPES","Only CD-ROM and hard disk images can be attached to the SATA controller.\n");
    MSG_Add("PROGRAM_IMGMOUNT_SATA_OR_SCSI","A drive is attached to either the SCSI host adapter or the SATA controller.\n");
    MSG_Add("PROGRAM_IMGMOUNT_SATA_HDD_DRIVE","A hard disk on the SATA controller needs a drive letter or number too: IMGMOUNT 2 image -fs none -sata 0\n");
    MSG_Add("PROGRAM_IMGMOUNT_SATA_NO_CONTROLLER","There is no SATA controller. Set the type in the [sata] section of the configuration.\n");
    MSG_Add("PROGRAM_IMGMOUNT_SATA_BAD_PORT","The SATA port of a drive is 0 to %u.\n");
    MSG_Add("PROGRAM_IMGMOUNT_SATA_PORT_USED","SATA port %u is in use already.\n");
    MSG_Add("PROGRAM_IMGMOUNT_USB_TYPES","Only CD-ROM and hard disk images can be attached to a USB controller.\n");
    MSG_Add("PROGRAM_IMGMOUNT_USB_ONLY","A drive is attached to only one of the SCSI host adapter, the SATA controller and a USB controller.\n");
    MSG_Add("PROGRAM_IMGMOUNT_USB_HDD_DRIVE","A hard disk on a USB controller needs a drive letter or number too: IMGMOUNT 2 image -fs none -usb 1:1\n");
    MSG_Add("PROGRAM_IMGMOUNT_USB_NO_CONTROLLER","There is no USB controller. Set the type in the [usb1] or [usb2] section of the configuration.\n");
    MSG_Add("PROGRAM_IMGMOUNT_USB_BAD_PORT","There is no such USB port. It is given as controller:port, both from 1, for example 1:2.\n");
    MSG_Add("PROGRAM_IMGMOUNT_USB_PORT_USED","USB port %s is in use already.\n");
    MSG_Add("PROGRAM_IMGMOUNT_ALREADY_MOUNTED_NUMBER","Drive number %d already mounted.\n");
    MSG_Add("PROGRAM_IMGMOUNT_CANT_CREATE","Cannot create drive from file.\n");
    MSG_Add("PROGRAM_IMGMOUNT_CANT_CREATE_PHYSFS","Cannot create PhysFS drive.\n");
    MSG_Add("PROGRAM_IMGMOUNT_MOUNT_NUMBER","Drive number %d mounted as %s\n");
    MSG_Add("PROGRAM_IMGMOUNT_NON_LOCAL_DRIVE", "The image must be on a host, local or network drive.\n");
    MSG_Add("PROGRAM_IMGMOUNT_MULTIPLE_NON_CUEISO_FILES", "Using multiple files is only supported for cue/iso images.\n");
    MSG_Add("PROGRAM_IMGMOUNT_MULTIPLE_USED","Multiple images given and another drive already uses multiple images\n");
    MSG_Add("PROGRAM_IMGMOUNT_MULTIPLE_NOTSUPPORTED","Multiple disk images not supported for that drive\n");
    MSG_Add("PROGRAM_IMGMOUNT_HD_FDPOSITION","Cannot mount hard drive in floppy position.\n");
    MSG_Add("PROGRAM_IMGMOUNT_FD_HDPOSITION","Cannot mount floppy in hard drive position.\n");
    MSG_Add("PROGRAM_IMGMOUNT_NOT_ASSIGNED","BIOS disk index does not have an image assigned");
    MSG_Add("PROGRAM_IMGMOUNT_INVALID_NUMBER","Invalid mount number\n");
    MSG_Add("PROGRAM_IMGMOUNT_INVALID_FSTYPE","Invalid fstype\n");
    MSG_Add("PROGRAM_IMGMOUNT_INVALID_SIZE","Invalid size parameter\n");
    MSG_Add("PROGRAM_IMGMOUNT_NOT_MOUNTED_NUMBER","Drive number %d is not mounted.\n");
    MSG_Add("PROGRAM_IMGMOUNT_UMOUNT_USAGE", "Incorrect IMGMOUNT unmount usage.\n");
    MSG_Add("PROGRAM_IMGMOUNT_INVALID_LETTER","Invalid drive letter");
    MSG_Add("PROGRAM_IMGMOUNT_CHOOSE_LETTER",
            "Partitions cannot be mounted in conflict with the standard INT 13h hard disk\n"
            "allotment. Choose a different drive letter to mount to.");
    MSG_Add("PROGRAM_IMGMOUNT_ELTORITO_NO_FILE",
            "Do not specify files when mounting floppy drives from El Torito bootable CDs\n");
    MSG_Add("PROGRAM_IMGMOUNT_RAMDRIVE_NO_FILE", "Do not specify files when mounting RAM drives\n");
    MSG_Add("PROGRAM_IMGMOUNT_INVALID_SECTORSIZE",
            "Sector size must be larger than 512 bytes and evenly divide the image cluster size of %lu bytes.\n");
    MSG_Add("PROGRAM_IMGMOUNT_OPEN_ERROR","Unable to open '%s'\n");
    MSG_Add("PROGRAM_IMGMOUNT_QCOW2_INVALID","qcow2 image '%s' is not supported\n");
    MSG_Add("PROGRAM_IMGMOUNT_GEOMETRY_ERROR", "Unable to detect geometry\n");
    MSG_Add("PROGRAM_IMGMOUNT_DOS_VERSION",
            "Mounting this image file requires a reported DOS version of %u.%u or higher.\n%s");
    MSG_Add("PROGRAM_IMGMOUNT_INVALID_FLOPPYSIZE","Floppy size not recognized\n");

    MSG_Add("PROGRAM_IMGMOUNT_HELP",
        "Mounts floppy, hard drive and optical disc images.\n"
        "\033[32;1mIMGMOUNT\033[0m \033[37;1mdrive\033[0m \033[36;1mfile\033[0m [-ro] [-t floppy] [-fs fat] [-size ss,s,h,c]\n"
        "\033[32;1mIMGMOUNT\033[0m \033[37;1mdrive\033[0m \033[36;1mfile\033[0m [-ro] [-t hdd] [-fs fat] [-size ss,s,h,c] [-ide controller]\n"
        "\033[32;1mIMGMOUNT\033[0m \033[37;1mdriveNum\033[0m \033[36;1mfile\033[0m [-ro] [-fs none] [-size ss,s,h,c] [-reservecyl #]\n"
        "\033[32;1mIMGMOUNT\033[0m \033[37;1mdrive\033[0m \033[36;1mfile\033[0m [-t iso] [-fs iso] [-scsi id|-sata port|-usb port]\n"
        "\033[32;1mIMGMOUNT\033[0m \033[37;1mdrive\033[0m [-t floppy] -bootcd cdDrive (or -el-torito cdDrive)\n"
        "\033[32;1mIMGMOUNT\033[0m \033[37;1mdrive\033[0m -t ram -size size\n"
        "\033[32;1mIMGMOUNT\033[0m -u \033[37;1mdrive|driveNum\033[0m (or \033[32;1mIMGMOUNT\033[0m \033[37;1mdrive|driveNum\033[0m \033[36;1mfile\033[0m [options] -u)\n"
        " \033[37;1mdrive\033[0m               Drive letter to mount the image at.\n"
        " \033[37;1mdriveNum\033[0m            Drive number to mount, where 0-1 are FDDs, 2-5 are HDDs.\n"
        " \033[36;1mfile\033[0m                Image filename(s), or \033[33;1mIMGMAKE.IMG\033[0m if not specified.\n"
        " -t iso              Image type is optical disc iso or cue / bin image.\n"
        " -t hdd|floppy|ram   Image type is hard disk (inc. VHD/HDI)|floppy|RAM drive.\n"
        " -fs iso             Filesystem is ISO 9660 (auto-assumed for .iso/.cue files).\n"
        " -fs fat             Filesystem is FAT - FAT12, FAT16 and FAT32 are supported.\n"
        " -fs none            Do not detect filesystem (auto-assumed for drive numbers).\n"
        " -reservecyl #       Report # number of cylinders less than actual in BIOS.\n"
        " -ide controller     Specify IDE controller (1m, 1s, 2m, 2s) to mount drive.\n"
        " -scsi id            Attach a CD-ROM or hard disk image to the SCSI adapter with this ID (0-6).\n"
        " -sata port          Attach a CD-ROM or hard disk image to this port (0-5) of the SATA controller.\n"
        " -usb port           Attach a CD-ROM or hard disk image to this port of a USB controller, 1:1 to 2:8.\n"
        " -size size|ss,s,h,c Specify the size in KB, or sector size and CHS geometry.\n"
        " -bootcd cdDrive     Specify the CD drive to load the bootable floppy from.\n"
        " -o partidx=#        Specify a hard disk partition number to mount as drive.\n"
        " -ro                 Mount image(s) read-only (or leading ':' for read-only).\n"
        " -u                  Unmount the drive or drive number.\n"
        " \033[32;1m-examples           Show some usage examples.\033[0m"
    );
    MSG_Add("PROGRAM_IMGMOUNT_EXAMPLE",
        "Some usage examples of IMGMOUNT:\n\n"
        "  \033[32;1mIMGMOUNT\033[0m                       - list mounted FAT/ISO drives & drive numbers\n"
        "  \033[32;1mIMGMOUNT C\033[0m                     - mount hard disk image \033[33;1mIMGMAKE.IMG\033[0m as C:\n"
#ifdef WIN32
        "  \033[32;1mIMGMOUNT C c:\\image.img\033[0m        - mount hard disk image c:\\image.img as C:\n"
        "  \033[32;1mIMGMOUNT D c:\\files\\game.iso\033[0m   - mount CD image c:\\files\\game.iso as D:\n"
#else
        "  \033[32;1mIMGMOUNT C ~/image.img\033[0m         - mount hard disk image ~/image.img as C:\n"
        "  \033[32;1mIMGMOUNT D ~/files/game.iso\033[0m    - mount CD image ~/files/game.iso as D:\n"
#endif
        "  \033[32;1mIMGMOUNT D cdaudio.cue\033[0m         - mount cue file of a cue/bin pair as CD drive\n"
        "  \033[32;1mIMGMOUNT 0 dos.ima\033[0m             - mount floppy image dos.ima as drive number 0\n"
        "                                   (\033[33;1mBOOT A:\033[0m will boot from drive if bootable)\n"
        "  \033[32;1mIMGMOUNT A -ro dos.ima\033[0m         - mount floppy image dos.ima as A: read-only\n"
        "  \033[32;1mIMGMOUNT A :dsk1.img dsk2.img\033[0m  - mount floppy images dsk1.img and dsk2.img as\n"
        "                                   A:, swappable via menu item \"Swap floppy\",\n"
        "                                   with dsk1.img read-only (but not dsk2.img)\n"
        "  \033[32;1mIMGMOUNT A -bootcd D\033[0m           - mount bootable floppy A: from CD drive D:\n"
        "  \033[32;1mIMGMOUNT C -t ram -size 10000\033[0m  - mount hard drive C: as a 10MB RAM drive\n"
        "  \033[32;1mIMGMOUNT D d.img -o partidx=4\033[0m  - mount 1st logical partition of d.img as D:\n"
        "  \033[32;1mIMGMOUNT C disk.img -u\033[0m         - force mount hard disk image disk.img as C:,\n"
        "                                   auto-unmount drive beforehand if necessary\n"
        "  \033[32;1mIMGMOUNT A -u\033[0m                  - unmount previously-mounted drive A:\n"
        );
    MSG_Add("PROGRAM_IMGMAKE_SYNTAX",
        "Creates floppy or hard disk images.\n"
        "Usage: \033[34;1mIMGMAKE [file] [-t type] [[-size size] | [-chs geometry]] [-spc] [-nofs]\033[0m\n"
        "  \033[34;1m[-bat] [-fat] [-fatcopies] [-rootdir] [-force]"
#ifdef WIN32
        " [-source source] [-retries #]"
#endif
        "\033[0m\n"
        "  file: Image file to create (or \033[33;1mIMGMAKE.IMG\033[0m if not set) - \033[31;1mpath on the host\033[0m\n"
        "  -t: Type of image.\n"
        "    \033[33;1mFloppy disk templates\033[0m (names resolve to floppy sizes in KB or fd=fd_1440):\n"
        "     fd_160 fd_180 fd_200 fd_320 fd_360 fd_400 fd_720 fd_1200 fd_1440 fd_2880\n"
        "    \033[33;1mHard disk templates:\033[0m\n"
        "     hd_250: 250MB, hd_520: 520MB, hd_1gig: 1GB, hd_2gig: 2GB, hd_4gig: 4GB,\n"
        "     hd_8gig: 8GB, hd_st251: 40MB, hd_st225: 20MB (geometry from old drives)\n"
        "    \033[33;1mCustom hard disks:\033[0m hd vhd (requires -size or -chs)\n"
        "  -size: Size of a custom hard disk image in MB (vhd: up to 2088960).\n"
        "  -chs: Disk geometry in cylinders(1-1023),heads(1-255),sectors(1-63).\n"
        "  -nofs: Add this parameter if a blank image should be created.\n"
        "  -force: Overwrite existing image file. -chs / -lba: Choose C/H/S or LBA.\n"
        "  -bat: Create a .bat file with the IMGMOUNT command required for this image.\n"
        "  -fat: Type (12, 16, or 32). -fatcopies: FAT table copies.\n"
        "  -spc: Sectors per cluster (must be power of 2). -label Drive label.\n"
        "  -rootdir: Root directory entries. -partofs: Start of hd partition.\n"
        "  -align: Align filesystem structures. In sectors, or add 'K' suffix for KB.\n"
#ifdef WIN32
        "  -source: drive letter - if specified the image is read from a floppy disk.\n"
        "  -retries: how often to retry when attempting to read a bad floppy disk(1-99).\n"
#endif
        "  \033[32;1m-examples: Show some usage examples.\033[0m"
        );
    MSG_Add("IMAGEMOUNT_CHANGE_DOSVER", "Mounting this type of disk images requires a reported DOS version of %s or higher.\n"
        "Do you want to auto - change the reported DOS version to %s now and mount the disk image ? ");
    MSG_Add("PROGRAM_IMGMAKE_EXAMPLE",
        "Some usage examples of IMGMAKE:\n\n"
        "  \033[32;1mIMGMAKE -t fd\033[0m                   - create a 1.44MB floppy image \033[33;1mIMGMAKE.IMG\033[0m\n"
        "  \033[32;1mIMGMAKE -t fd_1440 -force\033[0m       - force to create a floppy image \033[33;1mIMGMAKE.IMG\033[0m\n"
        "  \033[32;1mIMGMAKE dos.img -t fd_2880\033[0m      - create a 2.88MB floppy image named dos.img\n"
        "  \033[32;1mIMGMAKE new.vhd -t vhd -size 520\033[0m- create a 520MB Dynamic VHD named new.vhd\n"
#ifdef WIN32
        "  \033[32;1mIMGMAKE c:\\disk.img -t hd -size 50\033[0m      - create a 50MB HDD image c:\\disk.img\n"
        "  \033[32;1mIMGMAKE c:\\disk.img -t hd_520 -nofs\033[0m     - create a 520MB blank HDD image\n"
        "  \033[32;1mIMGMAKE c:\\disk.img -t hd_2gig -fat 32\033[0m  - create a 2GB FAT32 HDD image\n"
        "  \033[32;1mIMGMAKE c:\\disk.img -t hd -chs 130,2,17\033[0m - create a HDD image of specified CHS\n"
        "  \033[32;1mIMGMAKE c:\\disk.img -source a\033[0m           - read image from physical drive A:\n"
#else
        "  \033[32;1mIMGMAKE ~/disk.img -t hd -size 50\033[0m       - create a 50MB HDD image ~/disk.img\n"
        "  \033[32;1mIMGMAKE ~/disk.img -t hd_520 -nofs\033[0m      - create a 520MB blank HDD image\n"
        "  \033[32;1mIMGMAKE ~/disk.img -t hd_2gig -fat 32\033[0m   - create a 2GB FAT32 HDD image\n"
        "  \033[32;1mIMGMAKE ~/disk.img -t hd -chs 130,2,17\033[0m  - create a HDD image of specified CHS\n"
#endif
        );

#ifdef WIN32
    MSG_Add("PROGRAM_IMGMAKE_FLREAD",
        "Disk geometry: %d Cylinders, %d Heads, %d Sectors, %d Kilobytes\n\n");
    MSG_Add("PROGRAM_IMGMAKE_FLREAD2",
        "%s =good, %s =good after retries, ! =CRC error, x =sector not found, ? =unknown\n\n");
#endif
    MSG_Add("PROGRAM_IMGMAKE_FILE_EXISTS","The file \"%s\" already exists. You can specify \"-force\" to overwrite.\n");
    MSG_Add("PROGRAM_IMGMAKE_CANNOT_WRITE","The file \"%s\" cannot be opened for writing.\n");
    MSG_Add("PROGRAM_IMGMAKE_NOT_ENOUGH_SPACE","Not enough space available for the image file. Need %llu bytes.\n");
    MSG_Add("PROGRAM_IMGMAKE_PRINT_CHS","Creating image file \"%s\" with %u cylinders, %u heads and %u sectors\n");
    MSG_Add("PROGRAM_IMGMAKE_CANT_READ_FLOPPY","\n\nUnable to read floppy.");
    MSG_Add("PROGRAM_IMGMAKE_BADSIZE","Wrong -size or -chs arguments.\n");
    MSG_Add("PROGRAM_IMGMAKE_ALIGNMENT","Invalid alignment\n");
    MSG_Add("PROGRAM_IMGMAKE_PARTOFS", "Invalid -partofs\n");
    MSG_Add("PROGRAM_IMGMAKE_FAT","Invalid -fat option. Must be 12, 16, or 32\n");
    MSG_Add("PROGRAM_IMGMAKE_FATCOPIES","Invalid -fatcopies option\n");
    MSG_Add("PROGRAM_IMGMAKE_SPC","Invalid -spc option, out of range\n");
    MSG_Add("PROGRAM_IMGMAKE_SPC2","Invalid -spc option, must be a power of 2\n");
    MSG_Add("PROGRAM_IMGMAKE_ROOTDIR","Invalid -rootdir option\n");
    MSG_Add("PROGRAM_IMGMAKE_BOOTSECT", "Invalid bootsector position\n");
    MSG_Add("PROGRAM_IMGMAKE_VOLUME_ALIGN", "Sanity check failed: Volume size not aligned\n");
    MSG_Add("PROGRAM_IMGMAKE_FAT_ALIGN", "Sanity check failed: FAT tables not aligned\n");
    MSG_Add("PROGRAM_IMGMAKE_SECTPERFAT", "Error: Generated filesystem has more than 256 sectors per FAT and is not FAT32\n");
    MSG_Add("PROGRAM_IMGMAKE_VOLSIZE","Sanity check failed: Volume size not aligned\n");
    MSG_Add("PROGRAM_IMGMAKE_CLUSTERS","Error: Generated filesystem has too few clusters given the parameters\n");

    MSG_Add("PROGRAM_IMGMAKE_CLUSTERCOUNT", "Warning: Cluster count is too high given the volume size. Reporting a\n         smaller sector count.\n");
    MSG_Add("PROGRAM_IMGMAKE_CLUSTER_ALIGN","Sanity check failed: First cluster not aligned\n");
    MSG_Add("PROGRAM_IMGMAKE_CLUSTER_SIZE","WARNING: Cluster sizes >= 64KB are not compatible with MS-DOS and SCANDISK\n");

    MSG_Add("PROGRAM_KEYB_INFO","Codepage %i has been loaded\n");
    MSG_Add("PROGRAM_KEYB_INFO_LAYOUT","Codepage %i has been loaded for layout %s\n");
    MSG_Add("PROGRAM_KEYB_SHOWHELP","Configures a keyboard for a specific language.\n\n"
        "Usage: \033[32;1mKEYB\033[0m [keyboard layout ID [codepage number [codepage file]]]\n"
        "  layout ID        Name of layout or keyboard file (.kl) to load\n"
        "  codepage number  Number of codepage to load\n"
        "  codepage file    .cpi/.cpx file including specified codepage information\n"
        "  (.kl, .cpi/.cpx files shall be placed under the directory where dosbox-x\n"
        "   executable exists.)\n\n"
        "Some examples:\n"
        "  \033[32;1mKEYB\033[0m          Display currently loaded codepage.\n"
        "  \033[32;1mKEYB sp\033[0m       Load the Spanish (SP) layout, use an appropriate codepage.\n"
        "  \033[32;1mKEYB sp 850\033[0m   Load the Spanish (SP) layout, use codepage 850.\n"
        "  \033[32;1mKEYB sp 850 mycp.cpi\033[0m Same as above, but use file mycp.cpi.\n"
        "  \033[32;1mKEYB sp_mod 850\033[0m      Load keyboard layout from sp_mod.kl, use codepage 850.\n");
    MSG_Add("PROGRAM_KEYB_NOERROR","Keyboard layout %s loaded for codepage %i\n");
    MSG_Add("PROGRAM_KEYB_FILENOTFOUND","Keyboard file %s not found (or not a valid ID)\n\n");
    MSG_Add("PROGRAM_KEYB_INVALIDFILE","Keyboard file %s invalid\n");
    MSG_Add("PROGRAM_KEYB_LAYOUTNOTFOUND","No layout in %s for codepage %i\n");
    MSG_Add("PROGRAM_KEYB_INVCPFILE","None or invalid codepage file for layout %s\n\n");
    MSG_Add("INT21_6523_YESNO_CHARS", "yn");
    MSG_Add("PROGRAM_LABEL_HELP", "Creates, changes, or deletes the volume label of a drive.\n\nLABEL [drive:][label]\n\n  [drive:]\tSpecifies the drive letter\n  [label]\tSpecifies the volume label\n");
    MSG_Add("PROGRAM_LABEL_DELETE", "Delete the volume label (Y/N)? ");
    MSG_Add("PROGRAM_LABEL_TOOLONG", "Label is too long (more than 11 characters).\n");
    MSG_Add("PROGRAM_LABEL_BADCHARS", "Label has invalid characters.\n");
    MSG_Add("PROGRAM_LABEL_VOLUMEIS", "Volume in drive %c is %s\n");
    MSG_Add("PROGRAM_LABEL_NOLABEL", "Volume in drive %c has no label\n");
    MSG_Add("PROGRAM_MODE_USAGE","Configures system devices.\n\n"
            "\033[34;1mMODE\033[0m display-type       :display-type codes are "
            "\033[1mCO80\033[0m, \033[1mBW80\033[0m, \033[1mCO40\033[0m, \033[1mBW40\033[0m, or \033[1mMONO\033[0m\n"
            "\033[34;1mMODE CON COLS=\033[0mc \033[34;1mLINES=\033[0mn :columns and lines, c=80 or 132, n=25, 43, 50, or 60\n"
            "\033[34;1mMODE CON RATE=\033[0mr \033[34;1mDELAY=\033[0md :typematic rates, r=1-32 (32=fastest), d=1-4 (1=lowest)\n");
    MSG_Add("PROGRAM_MODE_INVALID_PARAMETERS","Invalid parameter(s).\n");
    MSG_Add("PROGRAM_MODE_STATUS",
            "Status for device CON:\n----------------------\nColumns=%d\nLines=%d\n");
    MSG_Add("PROGRAM_MODE_NOTSUPPORTED","\nCode page operation not supported on this device\n");
    MSG_Add("PROGRAM_MODE_RATE_DELAY","Rate and delay must be specified together\n");

    MSG_Add("PROGRAM_PORT_INVALID_NUMBER","Must specify a port number between 1 and 9.\n");
    MSG_Add("PROGRAM_VHDMAKE_WRITERR", "Could not write to new VHD image \"%s\", aborting.\n");
    MSG_Add("PROGRAM_VHDMAKE_REMOVEERR", "Could not erase file \"%s\"\n");
    MSG_Add("PROGRAM_VHDMAKE_RENAME", "You'll have to manually rename the newly created VHD image.\n");
    MSG_Add("PROGRAM_VHDMAKE_SUCCESS", "New VHD image successfully created. You can mount it with \033[34;1mIMGMOUNT\033[0m.\n");
    MSG_Add("PROGRAM_VHDMAKE_ERROPEN", "Error, could not open image file \"%s\".\n");
    MSG_Add("PROGRAM_VHDMAKE_BADSIZE", "Bad VHD size specified, aborting!\n");
    MSG_Add("PROGRAM_VHDMAKE_FNEEDED", "A pre-existing VHD image can't be silently overwritten without -f option!\n");
    MSG_Add("PROGRAM_VHDMAKE_BADPARENT", "The parent VHD image \"%s\" can't be opened for linking, aborting!\n");
    MSG_Add("PROGRAM_VHDMAKE_NOINFO", "Couldn't query info for \"%s\".\n");
    MSG_Add("PROGRAM_VHDMAKE_BLOCKSTATS", " with %d/%d blocks allocated.\n");
    MSG_Add("PROGRAM_VHDMAKE_INFO", "VHD \"%s\" type is %s.\nIts virtual size is %.02f MB");
    MSG_Add("PROGRAM_VHDMAKE_CANTMERGE", "%s is not a Differencing disk, can't merge!\n");
    MSG_Add("PROGRAM_VHDMAKE_MERGEREPORT", "%d sectors in %d blocks from \"%s\" merged into \"%s\".\n");
    MSG_Add("PROGRAM_VHDMAKE_MERGENODELETE", "Couldn't remove snapshot \"%s\", you'll have to do it yourself!");
    MSG_Add("PROGRAM_VHDMAKE_MERGEOKDELETE", "Snapshot VHD merged and deleted.\n");
    MSG_Add("PROGRAM_VHDMAKE_MERGEFAILED", "Failure while merging, aborted!\n");
    MSG_Add("PROGRAM_VHDMAKE_MERGEWARNCORRUPTION", " Parent \"%s\" contents could be corrupted!\n");
    MSG_Add("PROGRAM_VHDMAKE_ABSPATH", "Warning: an absolute path to parent prevents portability.\nPlease prefer a path relative to the differencing image file!\n");
    MSG_Add("PROGRAM_VHDMAKE_HELP",
        "Creates Dynamic or Differencing VHD images, converts raw images into Fixed VHD,\n"
        "shows information about VHD images and merges them.\n"
        "\033[32;1mVHDMAKE\033[0m [-f] new.vhd size[BKMGT]\n"
        "\033[32;1mVHDMAKE\033[0m \033[34;1m-convert\033[0m raw.hdd new.vhd\n"
        "\033[32;1mVHDMAKE\033[0m [-f] \033[34;1m-link\033[0m parent.vhd new.vhd\n"
        "\033[32;1mVHDMAKE\033[0m \033[34;1m-merge\033[0m delta.vhd\n"
        "\033[32;1mVHDMAKE\033[0m \033[34;1m-info\033[0m a.vhd\n"
        " -c | -convert  convert a raw hd image to Fixed VHD, renaming it to new.vhd\n"
        " -l | -link     create a new Differencing VHD new.vhd and link it to the\n"
        "                pre-existing parent image parent.vhd\n"
        " -f | -force    force overwriting a pre-existing image file\n"
        " -i | -info     show useful information about a.vhd image\n"
        " -m | -merge    merge differencing delta.vhd to its parent\n"
        " new.vhd        name of the new Dynamic VHD image to create\n"
        " size           disk size (eventually with size unit, Bytes is implicit)\n"
        "When converting a raw disk image to Fixed VHD, it has to be partitioned with\n"
        "MBR scheme and formatted with FAT format.\n"
        "When creating a Dynamic VHD, its size must range from 3 MB to 2040 GB.\n"
        "The Dynamic VHD created is not partitioned nor formatted: to directly mount to\n"
        "a drive letter with \033[34;1mIMGMOUNT\033[0m, please consider using \033[34;1mIMGMAKE\033[0m instead.\n"
        "A merged snapshot VHD is automatically deleted if merge is successful.\n");
	MSG_Add("PROGRAM_COLOR_HELP",
           "Sets the default console foreground and background colors.\n\n"
           "COLOR [attr]\n\n"
           "  attr        Specifies color attribute of console output\n\n"
           "Color attributes are specified by TWO hex digits -- the first\n"
           "corresponds to the background; the second to the foreground.\n"
           "Each digit can be any of the following values:\n\n"
           "    0 = Black       8 = Gray\n"
           "    1 = Blue        9 = Light Blue\n"
           "    2 = Green       A = Light Green\n"
           "    3 = Aqua        B = Light Aqua\n"
           "    4 = Red         C = Light Red\n"
           "    5 = Purple      D = Light Purple\n"
           "    6 = Yellow      E = Light Yellow\n"
           "    7 = White       F = Bright White\n\n"
           "If no argument is given, this command restores the original color.\n\n"
           "The COLOR command sets ERRORLEVEL to 1 if an attempt is made to execute\n"
           "the COLOR command with a foreground and background color that are the same.\n\n"
           "Example: \"COLOR fc\" produces light red on bright white\n");
    MSG_Add("PROGRAM_FLAGSAVE_UNFLAGALL","All files unflagged for saving.\n");
    MSG_Add("PROGRAM_FLAGSAVE_UNFLAGGED","File %s unflagged for saving.\n");
    MSG_Add("PROGRAM_FLAGSAVE_FLAGGED","File already flagged for saving - %s\n");
    MSG_Add("PROGRAM_FLAGSAVE_TOOMANY","Too many files to flag for saving.\n");
    MSG_Add("PROGRAM_FLAGSAVE_SAVED","File %s flagged for saving\n");
    MSG_Add("PROGRAM_FLAGSAVE_LIST","Files flagged for saving:\n");
    MSG_Add("PROGRAM_FLAGSAVE_HLP","Marks or flags files to be saved for the save state feature.\n\n"
             "FLAGSAVE [file(s) [/F] [/R]] [/U]\n\n"
            "  file(s)     Specifies one or more files to be flagged for saving.\n"
            "  /F          Forces to flag the file(s) even if they are not found.\n"
            "  /R          Removes flags from the specified file(s).\n"
            "  /U          Removes flags from all flagged files.\n\n"
            "Type FLAGSAVE without a parameter to list flagged files.\n");
    MSG_Add("PROGRAM_INT2FDBG_NOT_SET","INT 2Fh hook has not been set.\n");
    MSG_Add("PROGRAM_INT2FDBG_ALREADY","INT 2Fh hook has already been set.\n");
    MSG_Add("PROGRAM_INT2FDBG_HELP","Hooks INT 2Fh for debugging purposes.\n\n"
            "INT2FDBG [option]\n  /I      Installs hook\n\n"
            "It will hook INT 2Fh at the top of the call chain for debugging information.\n\n"
            "Type INT2FDBG without a parameter to show the current hook status.\n");
    MSG_Add("PROGRAM_SET80x25","Changes to 80x25 text mode.\n");
    MSG_Add("PROGRAM_SET80x43","Changes to 80x43 text mode.\n");
    MSG_Add("PROGRAM_SET80x50","Changes to 80x50 text mode.\n");
    MSG_Add("PROGRAM_SET80x60","Changes to 80x60 text mode.\n");
    MSG_Add("PROGRAM_SET132x25","Changes to 132x25 text mode.\n");
    MSG_Add("PROGRAM_SET132x43","Changes to 132x43 text mode.\n");
    MSG_Add("PROGRAM_SET132x50","Changes to 132x50 text mode.\n");
    MSG_Add("PROGRAM_SET132x60","Changes to 132x60 text mode.\n");
    MSG_Add("PROGRAM_DELTREE_HELP",
           "Deletes a directory and all the subdirectories and files in it.\n\n"
           "To delete one or more files and directories:\n"
           "DELTREE [/Y] [drive:]path [[drive:]path[...]]\n\n"
           "  /Y              Suppresses prompting to confirm you want to delete\n"
           "                  the subdirectory.\n"
           "  [drive:]path    Specifies the name of the directory you want to delete.\n\n"
           "Note: Use DELTREE cautiously. Every file and subdirectory within the\n"
           "specified directory will be deleted.\n");
    MSG_Add("PROGRAM_TREE_HELP",
           "Graphically displays the directory structure of a drive or path.\n\n"
           "TREE [drive:][path] [/F] [/A]\n\n"
           "  /F   Displays the names of the files in each directory.\n"
           "  /A   Uses ASCII instead of extended characters.\n");
    MSG_Add("PROGRAM_TITLE_HELP",
           "Sets the window title for the DOSBox-X window.\n\n"
           "TITLE [string]\n\n"
           "  string       Specifies the title for the DOSBox-X window.\n");
    MSG_Add("PROGRAM_CFGTOOL_HELP",
            "Starts DOSBox-X's graphical configuration tool.\n\n"
            "CFGTOOL\n\n"
            "Note: You can also use CONFIG command for command-line configurations.\n");
    MSG_Add("PROGRAM_IMGSWAP_HELP",
            "Swaps floppy, hard drive and optical disc images.\n\n"
            "\033[32;1mIMGSWAP\033[0m \033[37;1mdrive\033[0m \033[36;1m[position]\033[0m\n"
            " \033[37;1mdrive\033[0m               Drive letter to swap the image.\n"
            " \033[36;1m[position]\033[0m          Disk position to swap to.\n");
    MSG_Add("PROGRAM_INTRO_HELP",
            "A full-screen introduction to DOSBox-X.\n\nINTRO [/RUN] [CDROM|MOUNT|USAGE|WELCOME]\n");
    MSG_Add("PROGRAM_ELTORITO_LETTER","El Torito emulation requires a proper CD-ROM drive letter\n");
    MSG_Add("PROGRAM_ELTORITO_DRIVE_EXISTS","El Torito CD-ROM drive specified already exists as a non-CD-ROM device\n");
    MSG_Add("PROGRAM_ELTORITO_NOT_CDDRIVE","El Torito CD-ROM drive specified is not actually a CD-ROM drive\n");
    MSG_Add("PROGRAM_ELTORITO_REQUIRE_FLOPPY","El Torito emulation must be used with -t floppy at this time\n");
    MSG_Add("PROGRAM_ELTORITO_NO_BOOT_RECORD","El Torito CD-ROM boot record not found\n");
    MSG_Add("PROGRAM_ELTORITO_ENTRY_UNREADABLE","El Torito entries unreadable\n");
    MSG_Add("PROGRAM_ELTORITO_NO_BOOTABLE_FLOPPY","El Torito bootable floppy not found\n");
    MSG_Add("PROGRAM_ELTORITO_BOOTABLE_SECTION","Unable to locate bootable section\n");
    MSG_Add("PROGRAM_ELTORITO_BOOTSECTOR","El Torito boot sector unreadable\n");
    MSG_Add("PROGRAM_ELTORITO_ISOMOUNT","El Torito bootable CD: -fs iso mounting not supported\n");

    MSG_Add("PROGRAM_START_HELP_WIN",
            "Starts a separate window to run a specified program or command.\n\n"
            "START [+|-|_] command [arguments]\n\n"
            "  [+|-|_]: To maximize/minimize/hide the program.\n"
            "  The options /MAX, /MIN, /HID are also accepted.\n"
            "  command: The command, program or file to start.\n"
            "  arguments: Arguments to pass to the application.\n\n"
            "START opens the Windows command prompt automatically to run these commands\n"
            "and wait for a key press before exiting (specified by \"startincon\" option):\n%s\n\n"
            "Note: The path specified in this command is the path on the host system.\n");
    MSG_Add("PROGRAM_START_HELP",
            "Starts a separate window to run a specified program or command.\n\n"
            "START /OPEN file\nSTART command [arguments]\n\n"
            "  /OPEN: To open a file or URL with the associated program.\n"
            "  file: The file or URL to open with the associated program.\n"
            "  command: The command or program to start or run.\n"
            "  arguments: Arguments to pass to the application.\n\n"
            "Note: The path specified in this command is the path on the host system.\n");
    MSG_Add("PROGRAM_START_COMPLETED", "The command execution is completed.");
    MSG_Add("PROGRAM_START_COMMAND", "Starting %s...\n");
    MSG_Add("PROGRAM_START_CTRLC", "(Press Ctrl+C to exit immediately)\n");
    MSG_Add("PROGRAM_START_HOST_ERROR", "Error: START cannot launch application to run on your current host system.\n");
    MSG_Add("PROGRAM_START_LAUNCH_ERROR", "Error: START could not launch application.\n");
    MSG_Add("PROGRAM_UTF8_HELP",
            "Converts UTF-8 text to view in the current code page.\n\n"
            "UTF8 < [drive:][path]filename\ncommand-name | UTF8\n");
    MSG_Add("PROGRAM_UTF8_NO_TEXT","No input text found.\n");
    MSG_Add("PROGRAM_UTF8_INVALIDCP","Invalid code page for text conversion.\n");
    MSG_Add("PROGRAM_UTF8_NOT_UTF8","The input text is UTF-16.\n");
    MSG_Add("PROGRAM_UTF8_CONVERSION_ERROR","An error occurred during text conversion.\n");
    MSG_Add("PROGRAM_UTF16_HELP",
            "Converts UTF-16 text to view in the current code page.\n\n"
            "UTF16 [/BE|/LE] < [drive:][path]filename\ncommand-name | UTF16 [/BE|/LE]\n\n"
            "  /BE  Use UTF-16 Big Endian\n  /LE  Use UTF-16 Little Endian\n");
    MSG_Add("PROGRAM_VTEXT_HELP", "Changes V-text mode for the DOS/V emulation.\n\n"
            "VTEXT [mode]\n\n[mode] can be 0, 1, 2, for no V-text, V-text 1, and V-text 2 respectively.\n\n"
            "Type VTEXT without a parameter to show the current V-text mode status.\n");
    MSG_Add("PROGRAM_NMITEST_HELP", "Generates a non-maskable interrupt (NMI).\n\n"
            "NMITEST\n\nNote: This is a debugging tool to test if the interrupt handler works properly.\n");
    MSG_Add("PROGRAM_NMITEST_GENERATE_NMI","Generating a non-maskable interrupt (NMI)...\n");
    MSG_Add("PROGRAM_CAPMOUSE_HELP","Captures or releases the mouse inside DOSBox-X.\n\n"
            "CAPMOUSE [/C|/R]\n"
            "  /C Capture the mouse\n"
            "  /R Release the mouse\n");
    MSG_Add("PROGRAM_CAPMOUSE_MOUSE", "Mouse ");
    MSG_Add("PROGRAM_CAPMOUSE_CURRENTLY", "is currently ");
    MSG_Add("PROGRAM_CAPMOUSE_CAPTURED", "captured");
    MSG_Add("PROGRAM_CAPMOUSE_RELEASED", "released");
    MSG_Add("PROGRAM_AUTOTYPE_HELP",
            "Performs scripted keyboard entry into a running DOS program.\n\n"
            "AUTOTYPE [-list] [-w WAIT] [-p PACE] button_1 [button_2 [...]]\n\n"
            "Where:\n"
            "  -list:   prints all available button names.\n"
            "  -w WAIT: seconds before typing begins. Two second default; max of 30.\n"
            "  -p PACE: seconds between each keystroke. Half-second default; max of 10.\n\n"
            "  The sequence is comprised of one or more space-separated buttons.\n"
            "  Autotyping begins after WAIT seconds, and each button is entered\n"
            "  every PACE seconds. The , character inserts an extra PACE delay.\n\n"
            "Some examples:\n"
            "  \033[32;1mAUTOTYPE -w 1 -p 0.3 up enter , right enter\033[0m\n"
            "  \033[32;1mAUTOTYPE -p 0.2 f1 kp_8 , , enter\033[0m\n"
            "  \033[32;1mAUTOTYPE -w 1.3 esc enter , p l a y e r enter\033[0m\n");
    MSG_Add("PROGRAM_AUTOTYPE_NO_BINDINGS","AUTOTYPE: The mapper has no key bindings\n");
    MSG_Add("PROGRAM_AUTOTYPE_CLAMP_VALUE", "AUTOTYPE: bounding %s value of %.2f to %.2f\n");
    MSG_Add("PROGRAM_AUTOTYPE_INVALID_VALUE",
            "AUTOTYPE: %s value '%s' is not a valid floating point number\n");
    MSG_Add("PROGRAM_ADDKEY_HELP", "Generates artificial keypresses.\n\n"
            "ADDKEY [pmsec] [key]\n\n"
            "For example, the command below types \"dir\" followed by ENTER after 1 second:\n\n"
            "ADDKEY p1000 d i r enter\n\n"
            "You could also try AUTOTYPE command instead of this command to perform\n"
            "scripted keyboard entry into a running DOS program.\n");
    MSG_Add("PROGRAM_SETCOLOR_HELP", "Views or changes the text-mode color scheme settings.\n\n"
            "SETCOLOR [color# [value]]\n\nFor example:\n\n  SETCOLOR 0 (50,50,50)\n\n"
            "Change Color #0 to the specified color value\n\n  SETCOLOR 7 -\n\n"
            "Return Color #7 to the default color value\n\n  SETCOLOR 3 +\n\n"
            "Return Color #3 to the preset color value\n\n  SETCOLOR MONO\n\n"
            "Display current MONO mode status\n\n"
            "To change the current background and foreground colors, use COLOR command.\n");
    MSG_Add("PROGRAM_SETCOLOR_STATUS","MONO mode status: %s (video mode %d)\n");
    MSG_Add("PROGRAM_SETCOLOR_ACTIVE","active");
    MSG_Add("PROGRAM_SETCOLOR_INACTIVE","inactive");
    MSG_Add("PROGRAM_SETCOLOR_UNAVAILABLE","unavailable");
    MSG_Add("PROGRAM_SETCOLOR_MONO_MODE7","MONO mode status => active (video mode 7)\n");
    MSG_Add("PROGRAM_SETCOLOR_MONO_MODE3","MONO mode status => inactive (video mode 3)\n");
    MSG_Add("PROGRAM_SETCOLOR_MONO_FAIL","Failed to change MONO mode\n");
    MSG_Add("PROGRAM_SETCOLOR_MONO_SYNTAX","Must be + or - for MONO: %s\n");
    MSG_Add("PROGRAM_SETCOLOR_COLOR","Color %d: (%d,%d,%d) or #%02x%02x%02x\n");
    MSG_Add("PROGRAM_SETCOLOR_INVALID_NUMBER","Invalid color number - %s\n");
    MSG_Add("PROGRAM_SETCOLOR_INVALID_VALUE","Invalid color value - %s\n");
    MSG_Add("PROGRAM_SETCOLOR_NOT_SUPPORTED","Changing color scheme is not supported for the current video mode.\n");
    MSG_Add("PROGRAM_SWITCH_LANG", "You have changed the active code page to %d. Do you want to load language file %s for this code page ?");
    MSG_Add("PROGRAM_ALREADY_MOUNTED", "Drive %s: is already mounted. Unmount it first, and then try again.");
    MSG_Add("PROGRAM_DRIVE_NO_EXIST", "Drive %s: does not exist in the system.");
    MSG_Add("PROGRAM_DRIVE_WARN", "Do you really want to give DOSBox-X access to your real %s drive %s ?");
    MSG_Add("DRIVE_TYPE_FLOPPY", "floppy");
    MSG_Add("DRIVE_TYPE_REMOVABLE", "removable");
    MSG_Add("DRIVE_TYPE_NETWORK", "network");
    MSG_Add("DRIVE_TYPE_HARD", "hard");
    MSG_Add("DRIVE_TYPE_LOCAL", "local");
    MSG_Add("DRIVE_TYPE_CDROM", "CD-ROM");
    MSG_Add("PROGRAM_CDDRIVE_WARN", "CD drive %s is currently mounted with the image:\n\n"
            "%s\n\nDo you want to change the CD image now?");
    MSG_Add("PROGRAM_CDMOUNT_ERROR", "Could not mount the selected CD image.");
    MSG_Add("ELTORITO_IMAGE","El Torito floppy image");
    MSG_Add("RAM_FLOPPY_IMAGE","RAM floppy image");
    MSG_Add("PROGRAM_FLOPPY_WARN", "Floppy drive %s is currently mounted with the image:\n\n"
            "%s\n\nDo you want to change the floppy disk image now?");
    MSG_Add("PROGRAM_FLOPPYMOUNT_ERROR","Could not mount the selected floppy disk image.");
    MSG_Add("PROGRAM_MOUNT_MORE_IMAGES", "Do you want to mount more image file(s)?");
    MSG_Add("PROGRAM_MOUNT_PATH_TOOLONG","The path for the file(s) to mount is too long.");
    MSG_Add("PROGRAM_BOOT_FAILED","Drive %s: failed to boot.");
    MSG_Add("PROGRAM_MOUNT_FAILED","Drive %s: failed to mount.");
    MSG_Add("PROGRAM_MOUNT_IMAGE","Mounted %s to Drive %s:\n%s %s");
    MSG_Add("ARCHIVE","archive");
    MSG_Add("DISK_IMAGE","disk image");
    MSG_Add("READONLY_MODE", "Read-only mode");
    MSG_Add("PROGRAM_MOUNT_SELECT_DRIVE","Select a drive/directory to mount for Drive %s: as %s");
    MSG_Add("PROGRAM_MOUNT_CDROM_SUPPORT","Mounting a directory as CD-ROM gives an limited support");
    MSG_Add("PROGRAM_MOUNT_NOT_MOUNTED", "Drive %s: is not yet mounted.");
    MSG_Add("PROGRAM_PROGRAM_ALREADY", "Another program is already running.");
    MSG_Add("PROGRAM_SHELL_ALREADY", "Another shell is currently running.");
    MSG_Add("PROGRAM_MOUNT_SUCCESS","Drive %s is now mounted to:\n%s");
    MSG_Add("PROGRAM_WARN_QUICKLAUNCH", "Quick launch automatically mounts drive C in DOSBox-X.\n"
            "Drive C has already been mounted. Do you want to continue?");
    MSG_Add("PROGRAM_NO_EXECUTABLE", "Executable file not found.");
    MSG_Add("PROGRAM_EXEC_FINISHED", "Program has finished execution. Do you want to unmount Drive %s now?");
    MSG_Add("PROGRAM_ASK_CHCP","Drive %c: may require code page %d to be properly accessed.\n\n"
            "Do you want to change the current code page to %d now?\n");
    MSG_Add("PROGRAM_CHANGING_CODEPAGE","Changing code page");
    MSG_Add("MENU_DRIVE_NOTEXIST", "Drive does not exist or is mounted from disk image.");
    MSG_Add("MENU_SAVE_IMAGE_FAILED","Failed to save disk image.");
    MSG_Add("MENU_JP_CPONLY","This function is only available for the Japanese code page (932).");
    MSG_Add("MENU_CH_CPONLY","This function is only available for the Chinese code pages (936, 950, or 951).");
    MSG_Add("MENU_GLIDE_ERROR","Glide passthrough cannot be enabled. Check the Glide wrapper installation.");
    MSG_Add("MENU_HIGH_INTENSITY_ERROR", "High intensity is not supported for the current video mode.");
    MSG_Add("MENU_SAVE_FILE_ERROR","Cannot save to the file: %s");
    MSG_Add("MENU_INT2F_SUCCESS","The INT 2Fh hook has been successfully set.");
    MSG_Add("MENU_INT2F_ALREADY_SET","The INT 2Fh hook was already set up.");
    MSG_Add("QUIT_DISABLED","Quitting from DOSBox-X with this is currently disabled.");
    MSG_Add("QUIT_CONFIRM","This will quit from DOSBox-X.\nAre you sure?");
    MSG_Add("QUIT_GUEST_DISABLED","You cannot quit DOSBox-X while running a guest system.");
    MSG_Add("USB_UNPLUG_CONFIRM", "The guest system uses the drive on USB port %s. As with a real one, data that\nit has not written yet are lost if the drive is unplugged now. Remove it safely\nin the guest system first.\n\nUnplug it now?");
    MSG_Add("QUIT_GUEST_CONFIRM", "You are currently running a guest system.\nAre you sure to quit anyway now?");
    MSG_Add("QUIT_FILE_OPEN_DISABLED","You cannot quit DOSBox-X while one or more files are open.");
    MSG_Add("QUIT_FILE_OPEN_CONFIRM", "It may be unsafe to quit from DOSBox-X right now\n"
            "because one or more files are currently open.\nAre you sure to quit anyway now?");
    MSG_Add("QUIT_PROGRAM_DISABLED","You cannot quit DOSBox-X while running a program or game.");
    MSG_Add("QUIT_PROGRAM_CONFIRM","You are currently running a program or game.\nAre you sure to quit anyway now?");
    MSG_Add("SCALER_LOAD_WARN","This scaler may not work properly or have undesired effect:\n\n%s\n\n"
            "Do you want to force load the scaler?");
    MSG_Add("PIXEL_SHADER_WARN","This pixel shader may be unneeded or have undesired effect:\n\n%s\n\n"
            "Do you want to load the pixel shader anyway?\n\n"
            "(You may append 'forced' to the pixelshader setting to force load the pixel shader without this message)");
    MSG_Add("PIXEL_SHADER_LOADED", "Loaded pixel shader - %s");
    MSG_Add("MAPPEREDITOR_NOT_AVAILABLE","Mapper Editor is not currently available.");
    MSG_Add("OPL_REC_COMPLETED","Saved Raw OPL output to the file:\n\n%s");
    MSG_Add("OPL_CAPTURE_FAILED","Cannot capture Raw OPL output because ESFM native mode is being used by the current "
            "application, which is not supported by the Raw OPL format.");
    MSG_Add("TTF_DBCS_ONLY","This function is only available for the Chinese/Japanese/Korean code pages.");
    MSG_Add("SAVE_FAILED","Failed to save the current state.");
    MSG_Add("SAVE_CORRUPTED","Save state corrupted! Program may not work.");
    MSG_Add("SAVE_SCREENSHOT","Saved screenshot to the file:\n\n%s");

    const Section_prop * dos_section=static_cast<Section_prop *>(control->GetSection("dos"));
    hidefiles = dos_section->Get_string("drive z hide files");

    /*regular setup*/
    Add_VFiles(false);

#if WIN32
    if (dos_section->Get_bool("automount drive directories")) {
        Add_Existing_Drive_Directories();
    }
#endif
}
