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
#include <deque>
#include <map>
#include <stdlib.h>
#include <time.h>
#include <ctype.h>
#include <sys/stat.h>
#if defined(WIN32)
#include <io.h>
#endif
#if defined(WIN32) && defined(__MINGW32__)
# include <malloc.h>
#endif

#include "dosbox.h"
#include "bios.h"
#include "logging.h"
#include "mem.h"
#include "regs.h"
#include "dos_inc.h"
#include "drives.h"
#include "cross.h"
#include "control.h"
#include "support.h"
#include "menu.h"
#include "cdrom.h"
#include "ide.h"
#include "bios_disk.h"
#include "imagedisk_eltorito.h"
#include "callback.h"
#include "timer.h"

#define DOS_FILESTART 4

#define FCB_SUCCESS     0
#define FCB_READ_NODATA	1
#define FCB_READ_PARTIAL 3
#define FCB_ERR_NODATA  1
#define FCB_ERR_EOF     3
#define FCB_ERR_WRITE   1

extern bool log_int21;
extern bool log_fileio;
extern bool enable_share_exe, enable_dbcs_tables;
extern int dos_clipboard_device_access;
extern const char *dos_clipboard_device_name;

void DOS_AddDays(uint8_t days);

#if defined(__APPLE__) && defined(__MAC_OS_X_VERSION_MIN_REQUIRED) && __MAC_OS_X_VERSION_MIN_REQUIRED < 101200

#include <mach/mach_time.h>
#include <mach/mach.h>
#include <mach/thread_info.h>
#include <sys/time.h>
#include <errno.h>
#include <time.h>

#ifndef _MACPORTS_TIME_H_
typedef enum {
    _CLOCK_REALTIME = 0,
#if !defined(CLOCK_REALTIME)
#define CLOCK_REALTIME _CLOCK_REALTIME
#endif
    _CLOCK_MONOTONIC = 6,
#if !defined(CLOCK_MONOTONIC)
#define CLOCK_MONOTONIC _CLOCK_MONOTONIC
#endif
#if !defined(_POSIX_C_SOURCE) || defined(_DARWIN_C_SOURCE)
    _CLOCK_MONOTONIC_RAW = 4,
#if !defined(CLOCK_MONOTONIC_RAW)
#define CLOCK_MONOTONIC_RAW _CLOCK_MONOTONIC_RAW
#endif
    _CLOCK_MONOTONIC_RAW_APPROX = 5,
#if !defined(CLOCK_MONOTONIC_RAW_APPROX)
#define CLOCK_MONOTONIC_RAW_APPROX _CLOCK_MONOTONIC_RAW_APPROX
#endif
    _CLOCK_UPTIME_RAW = 8,
#if !defined(CLOCK_UPTIME_RAW)
#define CLOCK_UPTIME_RAW _CLOCK_UPTIME_RAW
#endif
    _CLOCK_UPTIME_RAW_APPROX = 9,
#if !defined(CLOCK_UPTIME_RAW_APPROX)
#define CLOCK_UPTIME_RAW_APPROX _CLOCK_UPTIME_RAW_APPROX
#endif
#endif
    _CLOCK_PROCESS_CPUTIME_ID = 12,
#if !defined(CLOCK_PROCESS_CPUTIME_ID)
#define CLOCK_PROCESS_CPUTIME_ID _CLOCK_PROCESS_CPUTIME_ID
#endif
    _CLOCK_THREAD_CPUTIME_ID = 16
#if !defined(CLOCK_THREAD_CPUTIME_ID)
#define CLOCK_THREAD_CPUTIME_ID _CLOCK_THREAD_CPUTIME_ID
#endif
} clockid_t;

#ifdef __cplusplus
extern "C" {
#endif

int clock_gettime(clockid_t clk_id, struct timespec* tp) {
    if (!tp) {
        errno = EINVAL;
        return -1;
    }

    switch (clk_id) {
        case CLOCK_REALTIME: {
            struct timeval now;
            if (gettimeofday(&now, NULL) != 0) return -1;
            tp->tv_sec = now.tv_sec;
            tp->tv_nsec = now.tv_usec * 1000;
            return 0;
        }

        case CLOCK_MONOTONIC:
        case CLOCK_MONOTONIC_RAW:
        case CLOCK_MONOTONIC_RAW_APPROX:
        case CLOCK_UPTIME_RAW:
        case CLOCK_UPTIME_RAW_APPROX: {
            static mach_timebase_info_data_t timebase_info = {0};
            if (timebase_info.denom == 0)
                mach_timebase_info(&timebase_info);

            uint64_t time = mach_absolute_time();
            uint64_t nsec = time * timebase_info.numer / timebase_info.denom;
            tp->tv_sec = nsec / 1000000000;
            tp->tv_nsec = nsec % 1000000000;
            return 0;
        }

        case CLOCK_PROCESS_CPUTIME_ID: {
            task_thread_times_info_data_t info;
            mach_msg_type_number_t count = TASK_THREAD_TIMES_INFO_COUNT;
            if (task_info(mach_task_self(), TASK_THREAD_TIMES_INFO,
                          (task_info_t)&info, &count) != KERN_SUCCESS) {
                errno = EINVAL;
                return -1;
            }
            uint64_t usec = info.user_time.seconds * 1000000 + info.user_time.microseconds +
                            info.system_time.seconds * 1000000 + info.system_time.microseconds;
            tp->tv_sec = usec / 1000000;
            tp->tv_nsec = (usec % 1000000) * 1000;
            return 0;
        }

        case CLOCK_THREAD_CPUTIME_ID: {
            thread_basic_info_data_t info;
            mach_msg_type_number_t count = THREAD_BASIC_INFO_COUNT;
            thread_act_t thread = mach_thread_self();
            kern_return_t kr = thread_info(thread, THREAD_BASIC_INFO,
                                           (thread_info_t)&info, &count);
            mach_port_deallocate(mach_task_self(), thread);
            if (kr != KERN_SUCCESS) {
                errno = EINVAL;
                return -1;
            }
            uint64_t usec = info.user_time.seconds * 1000000 + info.user_time.microseconds +
                            info.system_time.seconds * 1000000 + info.system_time.microseconds;
            tp->tv_sec = usec / 1000000;
            tp->tv_nsec = (usec % 1000000) * 1000;
            return 0;
        }

        default:
            errno = EINVAL;
            return -1;
    }
}

#ifdef __cplusplus
}
#endif
#endif // _MACPORTS_TIME_H_

#endif // __MAC_OS_X_VERSION_MIN_REQUIRED < 101200


Bitu DOS_FILES = 127;
DOS_File ** Files = NULL;
DOS_Drive * Drives[DOS_DRIVES] = {NULL};
bool force_sfn = false;
char * DBCS_upcase(char * str);
int sdrive = 0;

/* This is the LFN filefind handle that is currently being used, with normal values between
 * 0 and 254 for LFN calls. The value LFN_FILEFIND_INTERNAL and LFN_FILEFIND_IMG are used
 * internally by LFN and image handling functions. For non-LFN calls the value is fixed to
 * be LFN_FILEFIND_NONE as defined in drives.h. */
int lfn_filefind_handle = LFN_FILEFIND_NONE;

// A search owns a snapshot in the drive cache. Track it by DOS DTA (classic
// FindFirst) or DOS LFN search handle so abandoning an iteration releases it.
struct ActiveFindSnapshot {
    uint8_t drive;
    uint16_t id;
    uint32_t generation;
    DOS_Drive * instance;
    uint16_t psp;
    bool dta_wildcards;
    uint8_t spattern[11];   // the template the FindFirst wrote into the DTA
};

static std::map<uint64_t, ActiveFindSnapshot> active_dta_finds;
// DOS keeps the whole state of a 4Eh search in the DTA, so a program may save those
// bytes, run other searches through the same DTA and put them back, as a directory
// walk or a DOS extender relaying its DTA does. A search that another FindFirst through
// its DTA replaced is kept; past this many, the one read least recently goes.
static const size_t KEPT_SEARCHES_PER_DTA = 8;
static std::map<uint64_t, std::deque<ActiveFindSnapshot>> kept_dta_finds;
static std::map<uint8_t, ActiveFindSnapshot> active_lfn_finds;

static uint64_t FindDtaKey() {
    return (static_cast<uint64_t>(dos.psp()) << 32) |
           static_cast<uint64_t>(dos.dta());
}

static void ReleaseFindSnapshot(const ActiveFindSnapshot & snapshot) {
    if (snapshot.drive < DOS_DRIVES &&
        Drives[snapshot.drive] == snapshot.instance)
        snapshot.instance->FindClose(snapshot.id, snapshot.generation);
}

void DOS_CloseFindSnapshot(uint8_t handle) {
    auto found = active_lfn_finds.find(handle);
    if (found == active_lfn_finds.end())
        return;
    ReleaseFindSnapshot(found->second);
    active_lfn_finds.erase(found);
}

template <typename Key>
static void CloseFindSnapshotsForPSP(std::map<Key, ActiveFindSnapshot> & finds, uint16_t psp) {
    for (auto it = finds.begin(); it != finds.end(); ) {
        if (it->second.psp == psp && !it->second.dta_wildcards) {
            ReleaseFindSnapshot(it->second);
            it = finds.erase(it);
        } else {
            ++it;
        }
    }
}

// Release searches owned by a DOS program when it terminates, but not a 4Eh search
// with wildcards: its parent may go on with it through the DTA bytes it was given.
// TSR processes are deliberately excluded by the caller.
void DOS_CloseFindSnapshotsForPSP(uint16_t psp) {
    CloseFindSnapshotsForPSP(active_dta_finds, psp);
    CloseFindSnapshotsForPSP(active_lfn_finds, psp);
    for (auto kept = kept_dta_finds.begin(); kept != kept_dta_finds.end(); ) {
        auto & searches = kept->second;
        searches.erase(std::remove_if(searches.begin(), searches.end(), [&](const ActiveFindSnapshot & snapshot) {
            if (snapshot.psp != psp || snapshot.dta_wildcards) return false;
            ReleaseFindSnapshot(snapshot);
            return true;
        }), searches.end());
        if (searches.empty()) kept = kept_dta_finds.erase(kept);
        else ++kept;
    }
}

static void ReplaceCurrentFindSnapshot() {
    if (lfn_filefind_handle < LFN_FILEFIND_MAX) {
        DOS_CloseFindSnapshot(static_cast<uint8_t>(lfn_filefind_handle));
        return;
    }
    const auto key = FindDtaKey();
    auto found = active_dta_finds.find(key);
    if (found == active_dta_finds.end())
        return;
    auto & kept = kept_dta_finds[key];
    if (kept.size() == KEPT_SEARCHES_PER_DTA) {
        ReleaseFindSnapshot(kept.front());
        kept.pop_front();
    }
    kept.push_back(found->second);
    active_dta_finds.erase(found);
}

static bool NamesSearch(const ActiveFindSnapshot & snapshot, uint8_t drive, DOS_DTA & dta) {
    return snapshot.drive == drive && snapshot.id == dta.GetDirID();
}

static std::deque<ActiveFindSnapshot>::iterator FindKeptSearch(std::deque<ActiveFindSnapshot> & kept, uint8_t drive, DOS_DTA & dta) {
    return std::find_if(kept.begin(), kept.end(),
        [&](const ActiveFindSnapshot & snapshot) { return NamesSearch(snapshot, drive, dta); });
}

// A kept search read through its DTA is the last its DTA gives up.
static void ReadCurrentFindSnapshot(uint8_t drive, DOS_DTA & dta) {
    if (lfn_filefind_handle < LFN_FILEFIND_MAX)
        return;
    auto kept = kept_dta_finds.find(FindDtaKey());
    if (kept == kept_dta_finds.end())
        return;
    auto found = FindKeptSearch(kept->second, drive, dta);
    if (found == kept->second.end())
        return;
    const ActiveFindSnapshot snapshot = *found;
    kept->second.erase(found);
    kept->second.push_back(snapshot);
}

static void ForgetCurrentFindSnapshot(uint8_t drive, DOS_DTA & dta) {
    if (lfn_filefind_handle < LFN_FILEFIND_MAX) {
        active_lfn_finds.erase(static_cast<uint8_t>(lfn_filefind_handle));
        return;
    }
    // A search may end through another DTA its bytes were copied to, as DJGPP's findnext does.
    for (auto found = active_dta_finds.begin(); found != active_dta_finds.end(); ++found) {
        if (NamesSearch(found->second, drive, dta)) {
            active_dta_finds.erase(found);
            return;
        }
    }
    for (auto kept = kept_dta_finds.begin(); kept != kept_dta_finds.end(); ++kept) {
        auto ended = FindKeptSearch(kept->second, drive, dta);
        if (ended != kept->second.end()) {
            kept->second.erase(ended);
            if (kept->second.empty())
                kept_dta_finds.erase(kept);
            return;
        }
    }
}

static void RememberCurrentFindSnapshot(uint8_t drive, DOS_DTA & dta, bool wildcards) {
    if (drive >= DOS_DRIVES || !Drives[drive])
        return;
    uint16_t id = MAX_OPENDIRS;
    uint32_t generation = 0;
    if (!Drives[drive]->GetFindCacheID(dta, id, generation))
        return;
    const bool lfn = lfn_filefind_handle < LFN_FILEFIND_MAX;
    ActiveFindSnapshot snapshot = { drive, id, generation, Drives[drive], dos.psp(), wildcards && !lfn, {} };
    uint8_t block[DOS_DTA::SEARCH_SIZE];
    dta.GetBlock(block, sizeof(block));
    memcpy(snapshot.spattern, block + 1, sizeof(snapshot.spattern));
    if (lfn)
        active_lfn_finds[static_cast<uint8_t>(lfn_filefind_handle)] = snapshot;
    else
        active_dta_finds[FindDtaKey()] = snapshot;
}

// Whether the template in the DTA of a 4Eh search is another than the one its FindFirst wrote:
// a program put it there. Only a search the cache tracks is known.
bool DOS_FindTemplateEdited(uint8_t drive, DOS_DTA & dta, const uint8_t * spattern) {
    uint16_t id = MAX_OPENDIRS;
    uint32_t generation = 0;
    if (drive >= DOS_DRIVES || !Drives[drive] || !Drives[drive]->GetFindCacheID(dta, id, generation))
        return false;
    // The record of a search that was abandoned can outlive its slot: the cache empties its table
    // when it is full, and a drive mounted again numbers its searches anew.
    const auto names = [&](const ActiveFindSnapshot & snapshot) {
        return snapshot.drive == drive && snapshot.instance == Drives[drive] &&
               snapshot.id == id && snapshot.generation == generation;
    };
    // An FCB search comes back to the temporary DTA from the FCB, which holds a space where the
    // template has a zero (DOS_FCB::SetSearch).
    const bool from_fcb = dos.dta() == dos.tables.tempdta;
    const auto edited = [&](const ActiveFindSnapshot & snapshot) {
        for (size_t i = 0; i < sizeof(snapshot.spattern); i++)
            if (snapshot.spattern[i] != spattern[i] && !(from_fcb && !snapshot.spattern[i] && spattern[i] == ' '))
                return true;
        return false;
    };
    for (const auto & active : active_dta_finds)
        if (names(active.second)) return edited(active.second);
    for (const auto & kept : kept_dta_finds)
        for (const auto & snapshot : kept.second)
            if (names(snapshot)) return edited(snapshot);
    return false;
}

bool isDBCSCP(), isKanji1(uint8_t chr), shiftjis_lead_byte(int c);

bool DOS_GetFileAttrEx(char const* const name, struct stat *status, uint8_t hdrive)
{
	char fullname[DOS_PATHLENGTH];
	uint8_t drive;
	bool usehdrive=/*hdrive>=0&&(always true)*/hdrive<DOS_FILES;
	if (usehdrive)
		strcpy(fullname,name);
	else if (!DOS_MakeName(name, fullname, &drive))
		return false;
	return Drives[usehdrive?hdrive:drive]->GetFileAttrEx(fullname, status);
}

#if !defined(OSFREE)
#include "dos_network2.h"
#endif

uint8_t DOS_GetDefaultDrive(void) {
//	return DOS_SDA(DOS_SDA_SEG,DOS_SDA_OFS).GetDrive();
	uint8_t d = DOS_SDA(DOS_SDA_SEG,DOS_SDA_OFS).GetDrive();
	if( d != dos.current_drive ) LOG(LOG_DOSMISC,LOG_ERROR)("SDA drive %d not the same as dos.current_drive %d",d,dos.current_drive);
	return dos.current_drive;
}

void DOS_SetDefaultDrive(uint8_t drive) {
	if (dos_kernel_disabled) return;
//	if (drive<=DOS_DRIVES && ((drive<2) || Drives[drive])) DOS_SDA(DOS_SDA_SEG,DOS_SDA_OFS).SetDrive(drive);
	if (drive<DOS_DRIVES && ((drive<2) || Drives[drive])) {dos.current_drive = drive; DOS_SDA(DOS_SDA_SEG,DOS_SDA_OFS).SetDrive(drive);}
}

static bool DOS_PathPackName(char * name,bool quoted);
static bool DOS_FCBNameSpaced(const char * fcb);
static void DOS_PathSpacesLFN(char * name,const bool * soft);

bool DOS_MakeName(char const * const name,char * const fullname,uint8_t * drive) {
    if(!name || *name == 0 || *name == ' ' || *name == '\n' || *name == ':') {
		/* Both \0 and space are separators and
		 * empty filenames report file not found */
		DOS_SetError(DOSERR_FILE_NOT_FOUND);
		return false;
	}
	/* Room for any path the loop below takes (DOS_PATHLENGTH), behind a drive and the quote a
	 * long-name call puts around it */
	char names[DOS_PATHLENGTH+3];
	if (strlen(name)>=sizeof(names)) {
		DOS_SetError(DOSERR_PATH_NOT_FOUND);
		return false;
	}
	strcpy(names,name);
	char * name_int = names;
	/* An FCB's name, D:NAME    .EXT, cut at its first space. With long file names off, or a space
	 * inside the name or the extension, the name is read as any other below, so that space stays
	 * (FCB A B     TXT is A B.TXT in DOS) */
	if (uselfn && strlen(names)==14 && name_int[1]==':' && name_int[2]!='\\' && name_int[9]==' ' && name_int[10]=='.' && !DOS_FCBNameSpaced(name_int)) {
		for (unsigned int i=0;i<strlen(names);i++)
			if (i<10 && name_int[i]==32) {
				name_int[i]='.';
				name_int[i+1]=name_int[11]==32?0:toupper(name_int[11]);
				name_int[i+2]=name_int[12]==32?0:toupper(name_int[12]);
				name_int[i+3]=name_int[13]==32?0:toupper(name_int[13]);
				name_int[i+4]=0;
				break;
			} else if (i<10) name_int[i]=toupper(name_int[i]);
#if !defined(OSFREE)
# if defined(WIN32) && !(defined(__MINGW32__) && !defined(__MINGW64_VERSION_MAJOR))
	} else if (Network_IsNetworkResource(name)) {
		unsigned int j=0, k=name[0]=='"'?1:0;
		if (strlen(name)==2+k||name[2+k]=='*'||name[2+k]=='?'||name[2+k]=='\\'||(strlen(name)==3+k&&name[2+k]=='"')) {
			DOS_SetError(DOSERR_PATH_NOT_FOUND);
			return false;
		}
		if (!strchr(name+k+2,'\\')) {
			DOS_SetError(DOSERR_FILE_NOT_FOUND);
			return false;
		}
		for (unsigned int i=0;i<strlen(name);i++)
			if (name[i]!='"') fullname[j++]=name[i];
		fullname[j]=0;
		*drive=DOS_GetDefaultDrive();
		return true;
# endif
#endif
	}

    char tempdir[DOS_PATHLENGTH] = {};
    char upname[DOS_PATHLENGTH] = {};
    /* With long file names on, the spaces DOS_PathSpacesLFN keeps or drops: outside quotes, and any
     * space of a call that reads short names */
    bool soft[DOS_PATHLENGTH] = {}, tsoft[DOS_PATHLENGTH] = {};
    Bitu r,w, q=0;
	/* First get the drive */
	*drive = DOS_GetDefaultDrive();
	while (name_int[0]=='"') {
		q++;
		name_int++;
	}
	if (name_int[1]==':') {
		*drive=(name_int[0] | 0x20)-'a';
		name_int+=2;
	}
	if (*drive>=DOS_DRIVES || !Drives[*drive]) { 
		DOS_SetError(DOSERR_PATH_NOT_FOUND);
		return false; 
	}

	r=0;w=0;
	while (r<DOS_PATHLENGTH && name_int[r]!=0) {
		uint8_t c=(uint8_t)name_int[r++];
		if (c=='/') c='\\';
		else if (c=='"') {q++;continue;}
		else if (uselfn&&!force_sfn) {
			if (c==' ' && q/2*2 == q) {
				if (!w) continue;
				soft[w]=true;
			}
		} else {
			if ((c>='a') && (c<='z')) c-=32;
			/* With long file names off a space is part of a name, as in DOS, where 3Ch of
			 * F OO.TXT makes that name; each name's padding is dropped below */
			else if (c==' ' && !w) continue;
			else if (c==' ' && uselfn) soft[w]=true;
		}
		upname[w++]=(char)c;
        if(((IS_PC98_ARCH && shiftjis_lead_byte(c)) || (isDBCSCP() && isKanji1(c))) && r < DOS_PATHLENGTH && name_int[r] != 0) {
            /* The trailing byte is NOT ASCII and SHOULD NOT be converted to uppercase like ASCII */
            upname[w++]=name_int[r++];
        }
	}
	while (r>0 && name_int[r-1]==' ') r--;
	/* w as well as r: a trailing space is kept in upname but trimmed from r */
	if (r>=DOS_PATHLENGTH || w>=DOS_PATHLENGTH) { DOS_SetError(DOSERR_PATH_NOT_FOUND);return false; }
	upname[w]=0;

	/* Now parse the new file name to make the final filename */
	if (upname[0]!='\\') strcpy(fullname,Drives[*drive]->curdir);
	else fullname[0]=0;
	uint32_t lastdir=0;uint32_t t=0;
	bool lead = false;
	while (fullname[t]!=0) {
		if (lead) lead = false;
		else if ((IS_PC98_ARCH && shiftjis_lead_byte(fullname[t])) || (isDBCSCP() && isKanji1(fullname[t]))) lead = true;
		else if ((fullname[t]=='\\') && (fullname[t+1]!=0)) lastdir=t;
		t++;
	}
	r=0;w=0;
	tempdir[0]=0;
	lead=false;
	bool stop=false;
	while (!stop) {
		if (lead) lead=false;
		else if ((IS_PC98_ARCH && shiftjis_lead_byte(upname[r])) || (isDBCSCP() && isKanji1(upname[r]))) lead=true;
		else if ((upname[r]=='\\') || (upname[r]==0)){
			if (upname[r]==0) stop=true;
			tempdir[w]=0;
			if (!uselfn && !DOS_PathPackName(tempdir,q!=0)) {
				DOS_SetError(stop ? DOSERR_FILE_NOT_FOUND : DOSERR_PATH_NOT_FOUND);
				return false;
			}
			if (uselfn) DOS_PathSpacesLFN(tempdir,tsoft);
			if (tempdir[0]==0) { w=0;r++;continue;}
			if (strcmp(tempdir,".")==0) {
				tempdir[0]=0;			
				w=0;r++;
				continue;
			}

			int32_t iDown;
			bool dots = true;
			int32_t templen=(int32_t)strlen(tempdir);
			for(iDown=0;(iDown < templen) && dots;iDown++)
				if(tempdir[iDown] != '.')
					dots = false;

			// only dots?
			if (dots && (templen > 1)) {
				int32_t cDots = templen - 1;
				for(iDown=(int32_t)strlen(fullname)-1;iDown>=0;iDown--) {
					if(fullname[iDown]=='\\' || iDown==0) {
                        if (iDown > 0 && (IS_PC98_ARCH || isDBCSCP())) {
                            char c = fullname[iDown+1];
                            fullname[iDown+1] = 0;
                            char *p = strrchr_dbcs(fullname, '\\');
                            fullname[iDown+1] = c;
                            if (p==NULL || p-fullname<iDown) continue;
                        }
						lastdir = (uint32_t)iDown;
						cDots--;
						if(cDots==0)
							break;
					}
				}
				fullname[lastdir]=0;
				t=0;lastdir=0;
				bool lead2 = false;
				while (fullname[t]!=0) {
					if (lead2) lead2=false;
					else if ((IS_PC98_ARCH && shiftjis_lead_byte(upname[r])) || (isDBCSCP() && isKanji1(upname[r]))) lead2=true;
					else if ((fullname[t]=='\\') && (fullname[t+1]!=0)) lastdir=t;
					t++;
				}
				tempdir[0]=0;
				w=0;r++;
				continue;
			}
			

			lastdir=(uint32_t)strlen(fullname);

			if (lastdir!=0) strcat(fullname,"\\");
			if (!uselfn||force_sfn) {
				char * ext=strchr(tempdir,'.');
				if (ext) {
					if(strchr(ext+1,'.')) { 
					//another dot in the extension =>file not found
					//Or path not found depending on whether
					//we are still in dir check stage or file stage
						if(stop)
							DOS_SetError(DOSERR_FILE_NOT_FOUND);
						else
							DOS_SetError(DOSERR_PATH_NOT_FOUND);
						return false;
					}
					
					ext[4] = 0;
					if((strlen(tempdir) - strlen(ext)) > 8) memmove(tempdir + 8, ext, 5);
                } else {
                    tempdir[8] = 0;
                }
			}

			if (strlen(fullname)+strlen(tempdir)>=DOS_PATHLENGTH) {
				DOS_SetError(DOSERR_PATH_NOT_FOUND);return false;
			}
		   
			strcat(fullname,tempdir);
			tempdir[0]=0;
			w=0;r++;
			continue;
		}
		tsoft[w]=soft[r];
		tempdir[w++]=upname[r++];
	}
	return true;	
}

bool checkwat=false;
bool DOS_GetSFNPath(char const * const path,char * SFNPath,bool LFN) {
    char pdir[LFN_NAMELENGTH+4], *p;
    uint8_t drive;char fulldir[DOS_PATHLENGTH],LFNPath[CROSS_LEN];
    char name[DOS_NAMELENGTH_ASCII], lname[LFN_NAMELENGTH+1];
    uint32_t size,hsize;uint16_t date;uint16_t time;uint8_t attr;
    if (!DOS_MakeName(path,fulldir,&drive)) return false;
#if !defined(OSFREE)
# if defined(WIN32) && !(defined(__MINGW32__) && !defined(__MINGW64_VERSION_MAJOR))
	if (Network_IsNetworkResource(fulldir)) {
		strcpy(SFNPath,fulldir);
		return true;
	}
# endif
#endif
    sprintf(SFNPath,"%c:\\",drive+'A');
    strcpy(LFNPath,SFNPath);
    p = fulldir;
    if (*p==0) return true;
	RealPt save_dta=dos.dta();
	dos.dta(dos.tables.tempdta);
	DOS_DTA dta(dos.dta());
	int fbak=lfn_filefind_handle;
    for (char *s = strchr_dbcs(p,'\\'); s != NULL; s = strchr_dbcs(p,'\\')) {
		*s = 0;
		if (check_last_split_char(SFNPath, strlen(SFNPath), '\\'))
			sprintf(pdir,"\"%s%s\"",SFNPath,p);
		else
			sprintf(pdir,"\"%s\\%s\"",SFNPath,p);
		if (!strrchr(p,'*') && !strrchr(p,'?')) {
			*s = '\\';
			p = s + 1;
			lfn_filefind_handle=LFN_FILEFIND_INTERNAL;
			if (DOS_FindFirst(pdir,0xffff & DOS_ATTR_DIRECTORY & ~DOS_ATTR_VOLUME,false)) {
				lfn_filefind_handle=fbak;
				dta.GetResult(name,lname,size,hsize,date,time,attr);
				strcat(SFNPath,name);
				strcat(LFNPath,lname);
				strcat(SFNPath,"\\");
				strcat(LFNPath,"\\");
			}
			else {
				lfn_filefind_handle=fbak;
				dos.dta(save_dta);
				return false;
			}
		} else {
			strcat(SFNPath,p);
			strcat(LFNPath,p);
			strcat(SFNPath,"\\");
			strcat(LFNPath,"\\");
			*s = '\\';
			p = s + 1;
			break;
		}
    }
    if (p) {
		sprintf(pdir,"\"%s%s\"",SFNPath,p);
		lfn_filefind_handle=LFN_FILEFIND_INTERNAL;
		if (!strrchr(p,'*')&&!strrchr(p,'?')&&DOS_FindFirst(pdir,0xffff & ~DOS_ATTR_VOLUME,false)) {
			dta.GetResult(name,lname,size,hsize,date,time,attr);
			strcat(SFNPath,name);
			strcat(LFNPath,lname);
        } else if (checkwat) {
            lfn_filefind_handle=fbak;
            dos.dta(save_dta);
            return false;
		} else {
			strcat(SFNPath,p);
			strcat(LFNPath,p);
		}
		lfn_filefind_handle=fbak;
    }
	dos.dta(save_dta);
    if (LFN) strcpy(SFNPath,LFNPath);
    return true;
}

bool DOS_GetCurrentDir(uint8_t drive,char * const buffer, bool LFN) {
    if (drive==0) drive=DOS_GetDefaultDrive();
    else drive--;

    if ((drive>=DOS_DRIVES) || (!Drives[drive])) {
        DOS_SetError(DOSERR_INVALID_DRIVE);
        return false;
    }

    if (LFN && uselfn) {
        char cdir[DOS_PATHLENGTH+8],ldir[DOS_PATHLENGTH];

        if (strchr(Drives[drive]->curdir,' '))
            sprintf(cdir,"\"%c:\\%s\"",drive+'A',Drives[drive]->curdir);
        else
            sprintf(cdir,"%c:\\%s",drive+'A',Drives[drive]->curdir);

        if (!DOS_GetSFNPath(cdir,ldir,true))
            return false;

        strcpy(buffer,ldir+3);
        if (DOS_GetSFNPath(cdir,ldir,false))
            strcpy(Drives[drive]->curdir,ldir+3);
    } else {
        strcpy(buffer,Drives[drive]->curdir);
    }

    return true;
}

bool DOS_ChangeDir(char const * const dir) {
	uint8_t drive;char fulldir[DOS_PATHLENGTH];
	const char * testdir=dir;
	if (strlen(testdir) && testdir[1]==':') testdir+=2;
	size_t len=strlen(testdir);
	if (!len) {
		DOS_SetError(DOSERR_PATH_NOT_FOUND);
		return false;
	}
	if (!DOS_MakeName(dir,fulldir,&drive)) return false;
	if (strlen(fulldir) && check_last_split_char(testdir, len, '\\')) {
		DOS_SetError(DOSERR_PATH_NOT_FOUND);
		return false;
	}
	
	if (Drives[drive]->TestDir(fulldir)) {
		strcpy(Drives[drive]->curdir,fulldir);
		return true;
	} else {
		DOS_SetError(DOSERR_PATH_NOT_FOUND);
	}
	return false;
}

bool DOS_MakeDir(char const * const dir) {
	uint8_t drive;char fulldir[DOS_PATHLENGTH];
	size_t len = strlen(dir);
	if(!len || check_last_split_char(dir, len, '\\')) {
		DOS_SetError(DOSERR_PATH_NOT_FOUND);
		return false;
	}
	if (!DOS_MakeName(dir,fulldir,&drive)) return false;
	while (strlen(fulldir)&&(*(fulldir+strlen(fulldir)-1)=='.'||*(fulldir+strlen(fulldir)-1)==' ')) *(fulldir+strlen(fulldir)-1)=0;
#if !defined(OSFREE)
# if defined(WIN32) && !(defined(__MINGW32__) && !defined(__MINGW64_VERSION_MAJOR))
	if (Network_IsNetworkResource(dir)) return Network_MakeDir(dir);
# endif
#endif
	if(Drives[drive]->MakeDir(fulldir)) return true;

	/* Determine reason for failing */
	if(Drives[drive]->TestDir(fulldir)) 
		DOS_SetError(DOSERR_ACCESS_DENIED);
	else
		DOS_SetError(DOSERR_PATH_NOT_FOUND);
	return false;
}

bool DOS_RemoveDir(char const * const dir) {
/* We need to do the test before the removal as can not rely on
 * the host to forbid removal of the current directory.
 * We never change directory. Everything happens in the drives.
 */
	uint8_t drive;char fulldir[DOS_PATHLENGTH];
	if (!DOS_MakeName(dir,fulldir,&drive)) return false;
	/* Check if exists */
#if !defined(OSFREE)
# if defined(WIN32) && !(defined(__MINGW32__) && !defined(__MINGW64_VERSION_MAJOR))
	if (Network_IsNetworkResource(dir)) return Network_RemoveDir(dir);
# endif
#endif
	if(!Drives[drive]->TestDir(fulldir)) {
		DOS_SetError(DOSERR_PATH_NOT_FOUND);
		return false;
	}
	/* See if it's current directory */
    char currdir[DOS_PATHLENGTH]= { 0 }, lcurrdir[DOS_PATHLENGTH]= { 0 };
    DOS_GetCurrentDir(drive + 1 ,currdir, false);
    DOS_GetCurrentDir(drive + 1 ,lcurrdir, true);
    if(strcasecmp(currdir,fulldir) == 0 || (uselfn && strcasecmp(lcurrdir,fulldir) == 0)) {
		DOS_SetError(DOSERR_REMOVE_CURRENT_DIRECTORY);
		return false;
	}

	if(Drives[drive]->RemoveDir(fulldir)) return true;

	/* Failed. We know it exists and it's not the current dir */
	/* Assume non empty */
	DOS_SetError(DOSERR_ACCESS_DENIED);
	return false;
}

static bool PathExists(char const * const name) {
	const char* leading = strrchr_dbcs((char *)name,'\\');
	if(!leading) return true;
	char temp[CROSS_LEN];
	strcpy(temp,name);
	char * lead = strrchr_dbcs(temp,'\\');
	if (lead == temp) return true;
	*lead = 0;
	uint8_t drive;char fulldir[DOS_PATHLENGTH];
	if (!DOS_MakeName(temp,fulldir,&drive)) return false;
	if(!Drives[drive]->TestDir(fulldir)) return false;
	return true;
}

bool DOS_Rename(char const * const oldname,char const * const newname) {
	uint8_t driveold;char fullold[DOS_PATHLENGTH];
	uint8_t drivenew;char fullnew[DOS_PATHLENGTH];
	if (!DOS_MakeName(oldname,fullold,&driveold)) return false;
	if (!DOS_MakeName(newname,fullnew,&drivenew)) return false;
	while (strlen(fullnew)&&(*(fullnew+strlen(fullnew)-1)=='.'||*(fullnew+strlen(fullnew)-1)==' ')) *(fullnew+strlen(fullnew)-1)=0;
#if defined(WIN32) && !(defined(__MINGW32__) && !defined(__MINGW64_VERSION_MAJOR))
 #if !defined(OSFREE)
    if (Network_IsNetworkResource(oldname)) return Network_Rename(oldname,newname);
 #endif
#endif

	/* No tricks with devices */
	bool clip=false;
	if ( (DOS_FindDevice(oldname) != DOS_DEVICES) ||
	     (DOS_FindDevice(newname) != DOS_DEVICES) ) {
        if (!control->SecureMode()&&(dos_clipboard_device_access==3||dos_clipboard_device_access==4)) {
            if (DOS_FindDevice(oldname) == DOS_DEVICES) {
                const char* find_last;
                find_last=strrchr_dbcs(fullnew,'\\');
                if (find_last==NULL) find_last=fullnew;
                else find_last++;
                if (!strcasecmp(find_last, *dos_clipboard_device_name?dos_clipboard_device_name:"CLIP$"))
                    clip=true;
            }
        }
		if (!clip) {
			DOS_SetError(DOSERR_FILE_NOT_FOUND);
			return false;
		}
	}
	/* Must be on the same drive */
	if(driveold != drivenew) {
		DOS_SetError(DOSERR_NOT_SAME_DEVICE);
		return false;
	}
	uint16_t attr;
	/* Source must exist */
	if (!Drives[driveold]->GetFileAttr( fullold, &attr ) ) {
		if (!PathExists(oldname)) DOS_SetError(DOSERR_PATH_NOT_FOUND);
		else DOS_SetError(DOSERR_FILE_NOT_FOUND);
		return false;
	}
	/*Test if target exists => no access */
	if(Drives[drivenew]->GetFileAttr(fullnew,&attr)&&!(uselfn&&!force_sfn&&strcmp(fullold, fullnew)&&!strcasecmp(fullold, fullnew))) {
		/* MS-DOS names a directory in the new name's place 16, and any other entry 5 */
		DOS_SetError((attr & DOS_ATTR_DIRECTORY) ? DOSERR_REMOVE_CURRENT_DIRECTORY : DOSERR_ACCESS_DENIED);
		return false;
	}
	// Target directory must exist
	if (!PathExists(newname)) {
		DOS_SetError(DOSERR_PATH_NOT_FOUND);
		return false;
	}

#if defined (WIN32)
	if (clip) {
		uint16_t sourceHandle, targetHandle, toread = 0x8000;
		static uint8_t buffer[0x8000];
		bool failed = false;
		if (DOS_OpenFile(oldname,OPEN_READ,&sourceHandle) && DOS_OpenFile(newname,OPEN_WRITE,&targetHandle)) {
			do {
				if (!DOS_ReadFile(sourceHandle,buffer,&toread) || !DOS_WriteFile(targetHandle,buffer,&toread)) failed=true;
			} while (toread == 0x8000);
			if (!DOS_CloseFile(sourceHandle)||!DOS_CloseFile(targetHandle)) failed=true;
		} else failed=true;
		if (!failed&&Drives[drivenew]->FileUnlink(fullold)) return true;
	} else
#endif
#if !defined (WIN32)
	/* The clipboard device copies on a Windows build. There is no clipboard here to copy into, so
	 * the call fails rather than renaming the file to a name the program reads as a device. */
	if (clip) {
		DOS_SetError(DOSERR_ACCESS_DENIED);
		return false;
	}
#endif

	if (Drives[drivenew]->Rename(fullold,fullnew)) return true;
	/* Rename failed despite checks => no access */
	DOS_SetError(DOSERR_ACCESS_DENIED);
	return false;
}

static bool DOS_PathLeadByte(uint8_t c) {
	return (IS_PC98_ARCH && shiftjis_lead_byte(c)) || (isDBCSCP() && isKanji1(c));
}

/* A CD's search goes to MSCDEX, which reads the path itself: a search for the label alone returns
 * the label for any name in a directory that exists, then that directory's entries that match
 * the name, and a path that ends in a backslash names a directory and no entry in it */
static bool DOS_SearchIsOnCD(const char * search) {
	const uint8_t drive=(search[0] && search[1]==':') ? (uint8_t)((search[0] | 0x20)-'a') : DOS_GetDefaultDrive();
	return drive<DOS_DRIVES && dynamic_cast<isoDrive*>(Drives[drive])!=NULL;
}

/* What MS-DOS answers to the path of a program's AH=4Eh before it reads a directory, long names
 * off: a name a directory entry cannot hold, or a path that climbs above the root, is error 3;
 * a backslash that ends the path is 3 below the root and 18 at it; a path that resolves to the
 * root itself is 18, the root having no entry for itself; an extension with a space inside it
 * matches no entry. 0 lets the search go on. The emulator's own callers pass quoted paths to
 * DOS_FindFirst and are not asked this. On a CD, a path that ends in a backslash or resolves to
 * a directory is MSCDEX's to answer. */
uint16_t DOS_FindFirstPathError(const char * search) {
	if (strchr(search,'"')) return DOSERR_PATH_NOT_FOUND;
	const char * p=search;
	uint8_t drive=DOS_GetDefaultDrive();
	if (p[0] && p[1]==':') {
		drive=(p[0] | 0x20)-'a';
		p+=2;
		if (!*p) return DOSERR_PATH_NOT_FOUND;
	}
	if (drive>=DOS_DRIVES || !Drives[drive]) return 0;
	const bool on_cd=DOS_SearchIsOnCD(search);

	int depth=0;
	bool lead=false;
	if (*p!='\\' && *p!='/') {
		bool sep=true;
		for (const char * c=Drives[drive]->curdir;*c;c++) {
			if (lead) lead=false;
			else if (*c=='\\') { sep=true; continue; }
			else if (DOS_PathLeadByte((uint8_t)*c)) lead=true;
			if (sep) depth++;
			sep=false;
		}
	}
	bool dots_last=false;
	lead=false;
	for (const char * c=p, * start=p;;c++) {
		if (lead) {
			lead=false;
			if (*c) continue;
		}
		const uint8_t ch=(uint8_t)*c;
		if (ch && DOS_PathLeadByte(ch)) { lead=true; continue; }
		if (ch && ch!='\\' && ch!='/') continue;
		const size_t len=(size_t)(c-start);
		if (!len) {
			if (!ch && c>p && !on_cd) return depth==0 ? DOSERR_NO_MORE_FILES : DOSERR_PATH_NOT_FOUND;
		} else if (*start==' ') {
			return DOSERR_PATH_NOT_FOUND;
		} else {
			size_t dots=0;
			const char * dot=NULL;
			for (const char * d=start;d<c;d++) if (*d=='.') { dots++; if (!dot) dot=d; }
			if (dots==len) {
				if (len>2) return DOSERR_PATH_NOT_FOUND;
				if (len==2 && --depth<0) return DOSERR_PATH_NOT_FOUND;
				dots_last=true;
			} else {
				if (dot==start || dots>1) return DOSERR_PATH_NOT_FOUND;
				if (dot) {
					const char * ext_end=c;
					while (ext_end>dot+1 && ext_end[-1]==' ') ext_end--;
					if (memchr(dot+1,' ',(size_t)(ext_end-(dot+1)))) return ch ? DOSERR_PATH_NOT_FOUND : DOSERR_NO_MORE_FILES;
				}
				depth++;
				dots_last=false;
			}
		}
		if (!ch) break;
		start=c+1;
	}
	if (dots_last && depth==0 && !on_cd) return DOSERR_NO_MORE_FILES;
	return 0;
}

/* The length of a name or an extension cut to its field, its padding dropped; a double-byte
 * character the field's end would split is left out whole */
static size_t DOS_PathFieldLength(const char * s,const char * e,size_t width) {
	const char * end=s;
	while (end<e) {
		const size_t n=(DOS_PathLeadByte((uint8_t)*end) && end+1<e) ? 2 : 1;
		if ((size_t)(end-s)+n>width) break;
		end+=n;
	}
	while (end>s && end[-1]==' ') end--;
	return (size_t)(end-s);
}

/* One name of a path holding a space, long file names off, as DOS packs it into an entry: its
 * leading spaces dropped, then cut to its eight and three characters with their padding dropped.
 * "FOO     X.TXT" is FOO.TXT, "FOO.TX T" is FOO.TX, "FOO. TXT" is FOO. TX and "F OO.TXT" stays,
 * the space being part of the name. A name that starts with a dot keeps none of its spaces, so
 * ". " is the current directory. In a quoted path, the emulator's own way of passing a name with
 * its spaces, a name too long for its fields is no name (false), where packing it would reach
 * another file ("PROGRAM FILES" is not PROGRAM). No trail byte of a double-byte character is a
 * space or a dot, so both are looked for byte by byte. */
static bool DOS_PathPackName(char * name,bool quoted) {
	if (!strchr(name,' ')) return true;
	char * start=name+strspn(name," ");
	char * w=name;
	if (*start=='.') {
		for (const char * r=start;*r;r++)
			if (*r!=' ') *w++=*r;
		*w=0;
		return true;
	}
	char * end=start+strlen(start);
	char * dot=strchr(start,'.');
	/* a second dot stays for DOS_MakeName to refuse: "A.TXT B.TXT" is no name */
	if (dot && strchr(dot+1,'.')) return true;
	if (quoted && (DOS_PathFieldLength(start,dot ? dot : end,(size_t)-1)>8 || (dot && DOS_PathFieldLength(dot+1,end,(size_t)-1)>3)))
		return false;
	const size_t name_len=DOS_PathFieldLength(start,dot ? dot : end,8);
	memmove(w,start,name_len);
	w+=name_len;
	if (dot) {
		const size_t ext_len=DOS_PathFieldLength(dot+1,end,3);
		*w++='.';
		memmove(w,dot+1,ext_len);
		w+=ext_len;
	}
	*w=0;
	return true;
}

/* Whether an FCB's D:NAME    .EXT holds a space inside its name or anywhere before the end of its
 * extension: a name DOS holds with that space (A B     TXT, FOO     . TX). */
static bool DOS_FCBNameSpaced(const char * fcb) {
	size_t name_len=8, ext_len=3;
	while (name_len && fcb[2+name_len-1]==' ') name_len--;
	while (ext_len && fcb[11+ext_len-1]==' ') ext_len--;
	return (fcb[2]!=' ' && memchr(fcb+2,' ',name_len)) || memchr(fcb+11,' ',ext_len);
}

/* One name of a path, long file names on, whose soft spaces (outside quotes, or in a call that reads
 * short names) DOS_MakeName has kept: they stay where the name, packed as DOS packs it, is one DOS
 * holds with a space inside, so that a name listed with long names off reaches the same file after
 * they are turned on (F OO.TXT is not FOO.TXT); elsewhere, in a name whose fields exceed eight or
 * three characters, they are dropped, as the emulator always has. */
static void DOS_PathSpacesLFN(char * name,const bool * soft) {
	const size_t len=strlen(name);
	size_t i=0;
	while (i<len && !soft[i]) i++;
	if (i==len) return;
	char packed[DOS_PATHLENGTH], upper[DOS_PATHLENGTH];
	strcpy(packed,name);
	if (DOS_PathPackName(packed,true)) {
		strcpy(upper,packed);
		if (IS_PC98_ARCH || isDBCSCP()) DBCS_upcase(upper);
		else upcase(upper);
		/* F OO. is F OO, as the cache reads it */
		const size_t n=strlen(upper);
		if (n>1 && upper[n-1]=='.' && upper[n-2]!='.') upper[n-1]=0;
		if (DOS_ShortNameWithSpace(upper)) {
			strcpy(name,packed);
			return;
		}
	}
	char * w=name;
	for (i=0;i<len;i++)
		if (!soft[i]) *w++=name[i];
	*w=0;
}

/* What a path names, its dots and slashes resolved as DOS_MakeName resolves them; -1 where it does
 * not resolve. With parent_only, DOS_PATH_ABSENT stands for any name in a directory that exists. */
enum { DOS_PATH_NO_PARENT, DOS_PATH_ABSENT, DOS_PATH_FILE, DOS_PATH_DIR };
static int DOS_PathTarget(const char * path,bool parent_only) {
	char fullname[DOS_PATHLENGTH], parent[DOS_PATHLENGTH];
	uint8_t drive;
	if (!DOS_MakeName(path,fullname,&drive)) return -1;
	strcpy(parent,fullname);
	char * name=strrchr_dbcs(parent,'\\');
	if (name) *name=0;
	else parent[0]=0;
	if (!Drives[drive]->TestDir(parent)) return DOS_PATH_NO_PARENT;
	if (parent_only) return DOS_PATH_ABSENT;
	if (!fullname[0] || Drives[drive]->TestDir(fullname)) return DOS_PATH_DIR;
	return Drives[drive]->FileExists(fullname) ? DOS_PATH_FILE : DOS_PATH_ABSENT;
}

/* What MS-DOS 6.22 and 7.10 answer, long names off, by the call that reads the path; 0 lets the
 * call answer. 5Bh and 6Ch answer as the open or the create they make, and 4Bh as an open but
 * for a device, which it does not load. */
struct DOS_PathAnswers {
	uint8_t ah,al;          /* for AH=56h, AL=0 is the name renamed and AL=1 the new name */
	uint16_t name;          /* a last name an 8.3 entry cannot hold, or no name at all */
	uint16_t wildcard;      /* a wildcard in the last name */
	uint16_t root;          /* the root, where it is not the current directory */
	uint16_t root_current;  /* the root as the current directory */
	uint16_t device;        /* a device in a directory that exists */
	uint16_t no_parent;     /* asked before the call: the directory of the last name does not
	                         * exist, where the emulator's own answer is another */
	uint16_t dir,file,absent; /* the call failed with 2 or 3 and its name is a directory, a file,
	                           * or nothing in a directory that exists */
};

static const DOS_PathAnswers DOS_PathCalls[]={
	/*  AH  AL name wild root current device no_parent dir file absent */
	{0x3d,0,   2,   2,   5,     5,     0,     0,     5,   0,   2},  /* open */
	{0x3c,0,   2,   2,   5,     5,     0,     0,     5,   0,   0},  /* create */
	{0x41,0,   3,   3,   5,     5,     5,     0,     2,   0,   2},  /* delete */
	{0x43,0,   3,   3,   0,     0,     0,     0,     0,   0,   2},  /* get attributes */
	{0x43,1,   3,   3,   5,     5,     5,     0,     0,   0,   2},  /* set attributes */
	{0x3b,0,   3,   3,   0,     0,     0,     0,     0,   0,   0},  /* change directory */
	{0x39,0,   3,   3,   5,     5,     5,     0,     5,   5,   0},  /* make a directory */
	{0x3a,0,   3,  16,   0,     0,     5,     0,     0,   5,   3},  /* remove a directory */
	{0x56,0,   3,   3,   2,    16,     5,     0,     0,   0,   2},  /* rename, the name renamed */
	{0x56,1,   3,   3,   5,     5,     5,     3,     5,   5,   0},  /* rename, the new name */
	{0x4b,0,   2,   2,   5,     5,     2,     0,     5,   0,   2},  /* load, with or without running */
};

static const DOS_PathAnswers * DOS_PathAnswersOf(uint8_t ah,uint8_t al) {
	if (ah==0x5b) ah=0x3c;
	if (ah==0x4b) al=0;
	for (const DOS_PathAnswers & a : DOS_PathCalls)
		if (a.ah==ah && a.al==al) return &a;
	return NULL;
}

/* What MS-DOS answers to a program's path before the call reads a directory, long names off; 0
 * lets the call go on. The call's row in DOS_PathCalls gives the answers that differ by call: a
 * name an 8.3 entry cannot hold (a character such as " + ; [, a wildcard, two dots, no name
 * before its dot, three dots or more, a leading space, nothing at all), the root, a device. The
 * same for every call: a bad name in a directory's place, a climb above the root, a backslash
 * that ends a path below the root and a device in a directory that does not exist are 3. A space
 * inside a name is part of it, as DOS_MakeName reads it. \DEV\<device> is left as the device's
 * name. A network resource is the redirector's and passes untouched. late is set where the answer
 * comes from what the path names rather than from how it is spelt: a trailing backslash, and
 * everything after the walk. */
static uint16_t DOS_PathCheck(char * path,const DOS_PathAnswers * a,bool & late) {
	late=false;
#if !defined(OSFREE)
# if defined(WIN32) && !(defined(__MINGW32__) && !defined(__MINGW64_VERSION_MAJOR))
	if (Network_IsNetworkResource(path)) return 0;
# endif
#endif
	const char * p=path;
	uint8_t drive=DOS_GetDefaultDrive();
	if (p[0] && p[1]==':') {
		drive=(p[0] | 0x20)-'a';
		p+=2;
	}
	if (!*p) return a->name;
	if (drive>=DOS_DRIVES || !Drives[drive]) return 0;

	int depth=0;
	bool lead=false;
	if (*p!='\\' && *p!='/') {
		bool sep=true;
		for (const char * c=Drives[drive]->curdir;*c;c++) {
			if (lead) lead=false;
			else if (*c=='\\') { sep=true; continue; }
			else if (DOS_PathLeadByte((uint8_t)*c)) lead=true;
			if (sep) depth++;
			sep=false;
		}
	}
	bool root=false;
	lead=false;
	for (const char * c=p, * start=p;;c++) {
		if (lead) {
			lead=false;
			if (*c) continue;
		}
		const uint8_t ch=(uint8_t)*c;
		if (ch && DOS_PathLeadByte(ch)) { lead=true; continue; }
		if (ch && ch!='\\' && ch!='/') continue;
		const bool last=!ch;
		const size_t len=(size_t)(c-start);
		if (!len) {
			if (last && c>p) {
				late=true;
				if (depth>0) return DOSERR_PATH_NOT_FOUND;
				root=true;
			}
		} else if (strspn(start,".")>=len) {
			if (len>2) return last ? a->name : DOSERR_PATH_NOT_FOUND;
			if (len==2 && --depth<0) return DOSERR_PATH_NOT_FOUND;
			root=depth==0;
		} else {
			size_t dots=0;
			const char * dot=NULL;
			bool bad=*start==' ', wild=false, lead2=false;
			for (const char * d=start;d<c;d++) {
				if (lead2) { lead2=false; continue; }
				const uint8_t b=(uint8_t)*d;
				if (DOS_PathLeadByte(b)) lead2=true;
				else if (b=='.') { if (!dots++) dot=d; }
				else if (b=='*' || b=='?') wild=true;
				else if (strchr("\"+,;=[]|<>:",b)) bad=true;
			}
			if (bad || dots>1 || dot==start) return last ? a->name : DOSERR_PATH_NOT_FOUND;
			if (wild) return last ? a->wildcard : DOSERR_PATH_NOT_FOUND;
			depth++;
			root=false;
		}
		if (last) break;
		start=c+1;
	}
	late=true;
	if (root) return Drives[drive]->curdir[0] ? a->root : a->root_current;
	/* \DEV\ in the root is where DOS finds every device, a directory of that name or not */
	if ((p[0]=='\\' || p[0]=='/') && !strncasecmp(p+1,"DEV",3) && (p[4]=='\\' || p[4]=='/') && p[5] &&
		!strpbrk(p+5,"\\/") && DOS_FindDevice(p+5)!=DOS_DEVICES)
		memmove(path,p+5,strlen(p+5)+1);
	/* A device is reached only through a directory that exists: DOS_FindDevice tests the
	 * directory for NUL alone, and an open of D:\NOSUCH\CON would reach CON */
	if (DOS_FindDevice(path)!=DOS_DEVICES) return DOS_PathTarget(path,true)==DOS_PATH_NO_PARENT ? DOSERR_PATH_NOT_FOUND : a->device;
	if (a->no_parent && DOS_PathTarget(path,true)==DOS_PATH_NO_PARENT) return a->no_parent;
	return 0;
}

uint16_t DOS_PathCallError(char * path,uint8_t ah,uint8_t al) {
	const DOS_PathAnswers * const a=DOS_PathAnswersOf(ah,al);
	bool late;
	return a ? DOS_PathCheck(path,a,late) : 0;
}

/* 4301h, long names off, as MS-DOS reads it: how the path is spelt, then an attribute that is not
 * read-only, hidden, system or archive (5, whether the file exists or not), then the rest.
 * DOS_SetFileAttr instead keeps the directory bit as it was and succeeds, the guard against
 * Windows 95's setup turning WINBOOT.INI into a directory on a FAT image; MS-DOS refuses that
 * call, and the setup is made to run on MS-DOS. */
uint16_t DOS_PathSetAttrError(char * path,uint16_t attr) {
#if !defined(OSFREE)
# if defined(WIN32) && !(defined(__MINGW32__) && !defined(__MINGW64_VERSION_MAJOR))
	if (Network_IsNetworkResource(path)) return 0;
# endif
#endif
	bool late;
	const uint16_t error=DOS_PathCheck(path,DOS_PathAnswersOf(0x43,1),late);
	if (error && !late) return error;
	/* a drive that does not exist is the call's answer, 3, as for any other attribute */
	const uint8_t drive=(path[0] && path[1]==':') ? (uint8_t)((path[0] | 0x20)-'a') : DOS_GetDefaultDrive();
	if (drive>=DOS_DRIVES || !Drives[drive]) return 0;
	/* The directory bit is the emulator's own exception, not MS-DOS's: it answers 5 for CX=30h,
	 * and DOS_SetFileAttr keeps the directory bit as it was and succeeds, which is what lets
	 * Windows 95's setup turn WINBOOT.INI into a directory. The bit is dropped there. */
	if (attr & ~(DOS_ATTR_READ_ONLY|DOS_ATTR_HIDDEN|DOS_ATTR_SYSTEM|DOS_ATTR_ARCHIVE|DOS_ATTR_DIRECTORY)) return DOSERR_ACCESS_DENIED;
	return error;
}

/* A rename's two names, long names off, in the order MS-DOS reads them: how each is spelt, then
 * whether both are on one drive (17), then what the name renamed is (2 where it does not exist,
 * 3 where its directory does not), then what the new name points at */
uint16_t DOS_PathRenameError(char * oldname,char * newname) {
#if !defined(OSFREE)
# if defined(WIN32) && !(defined(__MINGW32__) && !defined(__MINGW64_VERSION_MAJOR))
	if (Network_IsNetworkResource(oldname) || Network_IsNetworkResource(newname)) return 0;
# endif
#endif
	bool old_late, new_late;
	const uint16_t old_error=DOS_PathCheck(oldname,DOS_PathAnswersOf(0x56,0),old_late);
	if (old_error && !old_late) return old_error;
	const uint16_t new_error=DOS_PathCheck(newname,DOS_PathAnswersOf(0x56,1),new_late);
	if (new_error && !new_late) return new_error;
	char fullold[DOS_PATHLENGTH], fullnew[DOS_PATHLENGTH];
	uint8_t driveold, drivenew;
	if (!DOS_MakeName(oldname,fullold,&driveold) || !DOS_MakeName(newname,fullnew,&drivenew)) return 0;
	if (driveold!=drivenew) return DOSERR_NOT_SAME_DEVICE;
	if (old_error || !new_error) return old_error;
	/* Renaming onto the clipboard device is the emulator's own extension, which copies the file
	 * there: DOS_Rename answers it, and the device answer is not this call's. The name is read as
	 * DOS_Rename reads it, its trailing dots and spaces taken off. */
	if ((dos_clipboard_device_access==3 || dos_clipboard_device_access==4) && DOS_FindDevice(oldname)==DOS_DEVICES) {
		const char * last=strrchr_dbcs(newname, '\\');
		const char * clip=*dos_clipboard_device_name ? dos_clipboard_device_name : "CLIP$";
		size_t len;
		last = last ? last+1 : newname;
		len = strlen(last);
		while (len && (last[len-1]=='.' || last[len-1]==' ')) len--;
		if (strlen(clip)==len && !strncasecmp(last, clip, len)) return 0;
	}
	switch (DOS_PathTarget(oldname,false)) {
		case DOS_PATH_NO_PARENT: return DOSERR_PATH_NOT_FOUND;
		case DOS_PATH_ABSENT: return DOSERR_FILE_NOT_FOUND;
		default: return new_error;
	}
}

/* After a call DOS_PathCallError let through failed with 2 or 3, long names off: what MS-DOS
 * answers by what the path names, its dots and slashes resolved first, as DOS_MakeName resolves
 * them. 3 where the directory its last name lies in does not exist, else the call's row in
 * DOS_PathCalls, the error left as it is where the row holds 0. */
void DOS_PathCallFailed(const char * path,uint8_t ah,uint8_t al) {
	if (dos.errorcode!=DOSERR_FILE_NOT_FOUND && dos.errorcode!=DOSERR_PATH_NOT_FOUND) return;
	const DOS_PathAnswers * const a=DOS_PathAnswersOf(ah,al);
	if (!a) return;
#if !defined(OSFREE)
# if defined(WIN32) && !(defined(__MINGW32__) && !defined(__MINGW64_VERSION_MAJOR))
	if (Network_IsNetworkResource(path)) return;
# endif
#endif
	uint16_t error=0;
	switch (DOS_PathTarget(path,false)) {
		case DOS_PATH_NO_PARENT: error=DOSERR_PATH_NOT_FOUND; break;
		case DOS_PATH_ABSENT: error=a->absent; break;
		case DOS_PATH_FILE: error=a->file; break;
		case DOS_PATH_DIR: error=a->dir; break;
		default: break;
	}
	if (error) DOS_SetError(error);
}

bool forcelfn = false;
static bool DOS_FindFirstIntoDTA(const char * search,uint16_t attr,bool fcb_findfirst) {
	ReplaceCurrentFindSnapshot();
	LOG(LOG_FILES,LOG_NORMAL)("file search attributes %X name %s",attr,search);
	DOS_DTA dta(dos.dta());
	uint8_t drive;char fullsearch[DOS_PATHLENGTH];
	char dir[DOS_PATHLENGTH];char pattern[DOS_PATHLENGTH];
	size_t len = strlen(search);
	const bool cd_dir = len && check_last_split_char(search, len, '\\') && DOS_SearchIsOnCD(search);
	if(len && check_last_split_char(search, len, '\\') && !( (len > 2) && (search[len - 2] == ':') && (attr == DOS_ATTR_VOLUME) ) && !cd_dir) { 
		//Dark Forces installer, but c:\ is alright for volume labels(exclusively set)
		DOS_SetError(DOSERR_NO_MORE_FILES);
		return false;
	}

	if (attr == DOS_ATTR_VOLUME && !DOS_SearchIsOnCD(search)) {
		const char* vol_pattern = search;

		/* Optional drive specification */
		if (search[1] == ':') {
			drive = (search[0] | 0x20) - 'a';
			vol_pattern = search + 2;
		}
		else {
			drive = DOS_GetDefaultDrive();
		}
		if (drive >= DOS_DRIVES || !Drives[drive]) {
			DOS_SetError(DOSERR_PATH_NOT_FOUND);
			return false;
		}
		sdrive = drive;
		while (*vol_pattern == '\\' || *vol_pattern == '/') vol_pattern++; /* Creative Sound Blaster Pro 2.0 INSTALL uses "A:\*.*" to read volume label */
		/* The label is the root's, whatever directory the path names once that directory exists:
		 * only the last name is compared, and a last name of dots names a directory, not a label */
		const char* vol_name = NULL;
		bool lead = false;
		for (const char* c = vol_pattern; *c; c++) {
			if (lead) lead = false;
			else if (DOS_PathLeadByte((uint8_t)*c)) lead = true;
			else if (*c == '\\' || *c == '/') vol_name = c;
		}
		if (vol_name) {
			char dir[DOS_PATHLENGTH], fulldir[DOS_PATHLENGTH];
			uint8_t dir_drive;
			const size_t dir_len = (size_t)(vol_name - search);
			if (dir_len >= sizeof(dir)) { DOS_SetError(DOSERR_PATH_NOT_FOUND); return false; }
			memcpy(dir, search, dir_len);
			dir[dir_len] = 0;
			if (!DOS_MakeName(dir, fulldir, &dir_drive) || !Drives[dir_drive]->TestDir(fulldir)) {
				DOS_SetError(DOSERR_PATH_NOT_FOUND);
				return false;
			}
			vol_pattern = vol_name + 1;
		}
		if (*vol_pattern && strspn(vol_pattern, ".") == strlen(vol_pattern)) {
			DOS_SetError(DOSERR_NO_MORE_FILES);
			return false;
		}
		dta.SetupSearch(drive, (uint8_t)attr, vol_pattern);

		/* A search for the label keeps its slot as one for a name does, so the next 4Eh in the
		 * same DTA and the program's end release it; without it the table fills */
		if (Drives[drive]->FindFirst("", dta, fcb_findfirst)) {
			RememberCurrentFindSnapshot(drive, dta, strpbrk(vol_pattern, "*?") != NULL);
			return true;
		}
		return false;
	}

	if (!DOS_MakeName(search,fullsearch,&drive)) return false;
	//Check for devices. FindDevice checks for leading subdir as well
	bool device = (DOS_FindDevice(search) != DOS_DEVICES);

	/* Split the search in dir and pattern */
	forcelfn = false;
	char *find_last = NULL;
#if defined(WIN32) && !(defined(__MINGW32__) && !defined(__MINGW64_VERSION_MAJOR))
#if !defined(OSFREE)
	bool net = Network_IsNetworkResource(search);
	if (net) forcelfn = true;
	char *p = net ? strchr_dbcs(fullsearch+(fullsearch[0]=='"'?3:2), '\\') : NULL;
	find_last = strrchr_dbcs(p != NULL ? p + 1 : fullsearch, '\\');
#endif
#else
	find_last = strrchr_dbcs(fullsearch,'\\');
#endif
	if (cd_dir) {
		/* MSCDEX reads "X\" as directory X and no entry in it: only the label can follow */
		if (attr != DOS_ATTR_VOLUME) {
			DOS_SetError(Drives[drive]->TestDir(fullsearch) ? DOSERR_NO_MORE_FILES : DOSERR_FILE_NOT_FOUND);
			return false;
		}
		strcpy(dir,fullsearch);
		pattern[0]=0;
	} else if (!find_last) {	/*No dir */
		strcpy(pattern,fullsearch);
		dir[0]=0;
	} else {
		*find_last=0;
		strcpy(pattern,find_last+1);
		strcpy(dir,fullsearch);
	}
#if defined(WIN32) && !(defined(__MINGW32__) && !defined(__MINGW64_VERSION_MAJOR))
#if !defined(OSFREE)
	if (!strlen(dir)&&Network_IsNetworkResource(pattern)) {forcelfn=false;return false;}
#endif
#endif

	// Silence CHKDSK "Invalid sub-directory entry"
	if (fcb_findfirst && !strcmp(search+1, ":????????.???") && attr==30) {
		std::string psp_name;
		DOS_MCB psp_mcb(dos.psp()-1);
		psp_name = psp_mcb.GetFileName();
		if (psp_name == "CHKDSK") attr&=~DOS_ATTR_DIRECTORY;
	}

	sdrive=drive;
	dta.SetupSearch(drive,(uint8_t)attr,pattern);
	forcelfn = false;

	if(device) {
		find_last = strrchr(pattern,'.');
		if(find_last) *find_last = 0;
		//TODO use current date and time
		dta.SetResult(pattern,pattern,0,0,0,0,DOS_ATTR_DEVICE);
		LOG(LOG_DOSMISC,LOG_WARN)("finding device %s",pattern);
		return true;
	}

#if defined(WIN32) && !(defined(__MINGW32__) && !defined(__MINGW64_VERSION_MAJOR))
#if !defined(OSFREE)
	if (net) return Network_FindFirst(dir,dta);
#endif
#endif
	if (Drives[drive]->FindFirst(dir,dta,fcb_findfirst)) {
		RememberCurrentFindSnapshot(drive, dta, strpbrk(pattern, "*?") != NULL);
		return true;
	}
	return false;
}

/* MS-DOS searches in a buffer of its own and copies it to the DTA once it has found an entry.
 * The search above writes the DTA as it goes, so one that found nothing puts back what the
 * DTA held: the search a program had in progress there goes on. The temporary DTA is this
 * DOS's own buffer and not a program's: it is left as the search left it, and the shell's
 * DIR reads from it the drive of a search that found nothing. The search of a long name
 * handle writes nothing in the DTA. */
bool DOS_FindFirst(const char * search,uint16_t attr,bool fcb_findfirst) {
	if (lfn_filefind_handle<LFN_FILEFIND_MAX || dos.dta()==dos.tables.tempdta) return DOS_FindFirstIntoDTA(search,attr,fcb_findfirst);
	DOS_DTA dta(dos.dta());
	uint8_t before[DOS_DTA::BLOCK_SIZE];
	dta.GetBlock(before,sizeof(before));
	if (DOS_FindFirstIntoDTA(search,attr,fcb_findfirst)) return true;
	dta.SetBlock(before,sizeof(before));
	return false;
}

bool DOS_FindNext(void) {
	DOS_DTA dta(dos.dta());
	uint8_t i = dta.GetSearchDrive();
	if(uselfn && (i >= DOS_DRIVES || !Drives[i])) i=sdrive;
	if(i >= DOS_DRIVES || !Drives[i]) {
		/* Corrupt search. */
		LOG(LOG_FILES,LOG_ERROR)("Corrupt search!!!!");
		DOS_SetError(DOSERR_NO_MORE_FILES); 
		return false;
	}
#if defined(WIN32) && !(defined(__MINGW32__) && !defined(__MINGW64_VERSION_MAJOR))
 #if !defined(OSFREE)
    unsigned int pos = lfn_filefind_handle>=LFN_FILEFIND_MAX?dta.GetDirID():lfn_id[lfn_filefind_handle];
	if (pos==65534) return Network_FindNext(dta);
 #endif
#endif
	const bool found = Drives[i]->FindNext(dta);
	if (found)
		ReadCurrentFindSnapshot(i, dta);
	else
		ForgetCurrentFindSnapshot(i, dta);
	return found;
}


bool DOS_ReadFile(uint16_t entry,uint8_t * data,uint16_t * amount,bool fcb) {

//#if defined(WIN32) && !(defined(__MINGW32__) && !defined(__MINGW64_VERSION_MAJOR))
#if defined(WIN32)
#if !defined(OSFREE) && !defined(HX_DOS)
    if(Network_IsActiveResource(entry))
        return Network_ReadFile(entry, data, amount);
#endif
#endif

	uint32_t handle = fcb?entry:RealHandle(entry);
	if (handle>=DOS_FILES) {
		DOS_SetError(DOSERR_INVALID_HANDLE);
		return false;
	}

	if (!Files[handle] || !Files[handle]->IsOpen()) {
		DOS_SetError(DOSERR_INVALID_HANDLE);
		return false;
	}

    if (log_fileio) {
        LOG(LOG_FILES, LOG_DEBUG)("Reading %d bytes from %s ", *amount, Files[handle]->name);
    }
/*
	if ((Files[handle]->flags & 0x0f) == OPEN_WRITE)) {
		DOS_SetError(DOSERR_INVALID_HANDLE);
		return false;
	}
*/
	uint16_t toread=*amount;
	bool ret=Files[handle]->Read(data,&toread);
	*amount=toread;
	return ret;
}

bool DOS_WriteFile(uint16_t entry,const uint8_t * data,uint16_t * amount,bool fcb) {
	if (dos_kernel_disabled) E_Exit("Attempt to write to DOS file handle while guest OS is running");

#if defined(WIN32) && !(defined(__MINGW32__) && !defined(__MINGW64_VERSION_MAJOR))
#if !defined(OSFREE)
    if(Network_IsActiveResource(entry))
        return Network_WriteFile(entry, data, amount);
#endif
#endif

	uint32_t handle = fcb?entry:RealHandle(entry);
	if (handle>=DOS_FILES) {
		DOS_SetError(DOSERR_INVALID_HANDLE);
		return false;
	}

	if (!Files[handle] || !Files[handle]->IsOpen()) {
		DOS_SetError(DOSERR_INVALID_HANDLE);
		return false;
	}

    if (log_fileio) {
        LOG(LOG_FILES, LOG_DEBUG)("Writing %d bytes to %s", *amount, Files[handle]->name);
    }
/*
	if ((Files[handle]->flags & 0x0f) == OPEN_READ)) {
		DOS_SetError(DOSERR_INVALID_HANDLE);
		return false;
	}
*/
	uint16_t towrite=*amount;
	bool ret=Files[handle]->Write(data,&towrite);
	*amount=towrite;
	return ret;
}

bool DOS_SeekFile(uint16_t entry,uint32_t * pos,uint32_t type,bool fcb) {
	uint32_t handle = fcb?entry:RealHandle(entry);
	if (handle>=DOS_FILES) {
		DOS_SetError(DOSERR_INVALID_HANDLE);
		return false;
	}
#if defined(WIN32) && !(defined(__MINGW32__) && !defined(__MINGW64_VERSION_MAJOR))
# if !defined(OSFREE)
    if(Network_IsActiveResource(entry))
		return Network_SeekFile(entry,pos,type);
# endif
#endif
	if (!Files[handle] || !Files[handle]->IsOpen()) {
		DOS_SetError(DOSERR_INVALID_HANDLE);
		return false;
	}

	if (log_fileio) {
		LOG(LOG_FILES, LOG_DEBUG)("Seeking to %d bytes from position type (%d) in %s ", *pos, type, Files[handle]->name);
	}

	return Files[handle]->Seek(pos,type);
}

/* ert, 20100711: Locking extensions */
bool DOS_LockFile(uint16_t entry, uint8_t mode, uint32_t pos, uint32_t size) {
#if defined(WIN32) && !(defined(__MINGW32__) && !defined(__MINGW64_VERSION_MAJOR))
# if !defined(OSFREE)
    if(Network_IsActiveResource(entry))
        return Network_LockFile(entry, mode, pos, size);
# endif
#endif
    uint32_t handle = RealHandle(entry);
    if(handle >= DOS_FILES) {
        DOS_SetError(DOSERR_INVALID_HANDLE);
        return false;
    }
    if(!Files[handle] || !Files[handle]->IsOpen()) {
        DOS_SetError(DOSERR_INVALID_HANDLE);
        return false;
    }
    return Files[handle]->LockFile(mode, pos, size);
}

bool DOS_CloseFile(uint16_t entry, bool fcb, uint8_t * refcnt) {
	uint32_t handle = fcb?entry:RealHandle(entry);
	if (handle>=DOS_FILES) {
		DOS_SetError(DOSERR_INVALID_HANDLE);
		return false;
	}
#if defined(WIN32) && !(defined(__MINGW32__) && !defined(__MINGW64_VERSION_MAJOR))
# if !defined(OSFREE)
    if(Network_IsActiveResource(entry))
		return Network_CloseFile(entry);
# endif
#endif

    if ((Files && !Files[handle]) || !Files) {
		DOS_SetError(DOSERR_INVALID_HANDLE);
		return false;
	}
    if (Files[handle]->IsOpen()) {
        if (log_fileio) {
            LOG(LOG_FILES, LOG_NORMAL)("Closing file %s", Files[handle]->name);
        }
        Files[handle]->Close();
	}

	DOS_PSP psp(dos.psp());
	if (!fcb) psp.SetFileHandle(entry,0xff);

	Bits refs=Files[handle]->RemoveRef();
	if (refs<=0) {
		if (!Files[handle]->neverclose) { // Prevent removal of CON/AUX/PRN from SFT
			delete Files[handle];
			Files[handle]=nullptr;
		}
	}
	if (refcnt!=NULL) *refcnt=static_cast<uint8_t>(refs+1);
	return true;
}

bool DOS_FlushFile(uint16_t entry) {
	uint32_t handle=RealHandle(entry);
	if (handle>=DOS_FILES) {
		DOS_SetError(DOSERR_INVALID_HANDLE);
		return false;
	}
#if defined(WIN32) && !(defined(__MINGW32__) && !defined(__MINGW64_VERSION_MAJOR))
 #if !defined(OSFREE)
    if(Network_IsActiveResource(entry))
		return Network_FlushFile(entry);
 #endif
#endif
	if (!Files[handle] || !Files[handle]->IsOpen()) {
		DOS_SetError(DOSERR_INVALID_HANDLE);
		return false;
	}

	LOG(LOG_DOSMISC,LOG_DEBUG)("FFlush used.");

    Files[handle]->Flush();
	return true;
}

#if defined(OSFREE)
bool openfile_deny_non_z=true;
#endif

bool DOS_CreateFile(char const * name,uint16_t attributes,uint16_t * entry,bool fcb) {
	// Creation of a device is the same as opening it
	// Tc201 installer
	if (DOS_FindDevice(name) != DOS_DEVICES)
		return DOS_OpenFile(name, OPEN_READ, entry, fcb);

	LOG(LOG_FILES,LOG_NORMAL)("file create attributes %X file %s",attributes,name);
	char fullname[DOS_PATHLENGTH];uint8_t drive;
	DOS_PSP psp(dos.psp());
	if (!DOS_MakeName(name,fullname,&drive)) return false;

#if defined(OSFREE)
	/* in OSFREE mode, only drive Z: is permitted */
	if (drive != 25 && openfile_deny_non_z) {
		LOG(LOG_FILES,LOG_NORMAL)("OSFREE policy: access denied to drive %c -> %s",drive+'A',fullname);
		DOS_SetError(DOSERR_ACCESS_DENIED);
		return false;
	}
#endif

	while (strlen(fullname)&&(*(fullname+strlen(fullname)-1)=='.'||*(fullname+strlen(fullname)-1)==' ')) *(fullname+strlen(fullname)-1)=0;
#if defined(WIN32) && !(defined(__MINGW32__) && !defined(__MINGW64_VERSION_MAJOR))
# if !defined(OSFREE)
    if(Network_IsNetworkResource(name))
		return Network_CreateFile(name,attributes,entry);
# endif
#endif

	/* Check for a free file handle */
	uint8_t handle=(uint8_t)DOS_FILES;uint8_t i;
	for (i=0;i<DOS_FILES;i++) {
		if (!Files[i]) {
			handle=i;
			break;
		}
	}
	if (handle==DOS_FILES) {
		DOS_SetError(DOSERR_TOO_MANY_OPEN_FILES);
		return false;
	}
	/* We have a position in the main table now find one in the psp table */
	*entry = fcb?handle:psp.FindFreeFileEntry();
	if (*entry==0xff) {
		DOS_SetError(DOSERR_TOO_MANY_OPEN_FILES);
		return false;
	}
	/* Don't allow directories to be created */
	if (attributes&DOS_ATTR_DIRECTORY) {
		DOS_SetError(DOSERR_ACCESS_DENIED);
		return false;
	}
	bool foundit=Drives[drive]->FileCreate(&Files[handle],fullname,attributes);
	if (foundit) { 
		if (Files[handle]) {
			Files[handle]->SetDrive(drive);
			Files[handle]->AddRef();
			Files[handle]->drive = drive;
		}
		if (!fcb) psp.SetFileHandle(*entry,handle);
		return true;
	} else {
		if(dos.errorcode==DOSERR_ACCESS_DENIED||dos.errorcode==DOSERR_WRITE_PROTECTED) return false;
		if(!PathExists(name)) DOS_SetError(DOSERR_PATH_NOT_FOUND); 
		else DOS_SetError(DOSERR_FILE_NOT_FOUND);
		return false;
	}
}

bool DOS_OpenExistingSFTEntry(uint16_t jft_handle,int sft_handle) {
	DOS_PSP psp(dos.psp());

	if (sft_handle >= 0 && sft_handle < 255 && Files[sft_handle] != NULL)
		psp.SetFileHandle(jft_handle,sft_handle);
	else
		psp.SetFileHandle(jft_handle,0xFF);

	return true;
}

bool DOS_OpenFile(char const * name,uint8_t flags,uint16_t * entry,bool fcb) {
	/* First check for devices */
	if (flags>2) LOG(LOG_FILES,LOG_NORMAL)("Special file open command %X file %s",flags,name); // FIXME: Why? Is there something about special opens DOSBox doesn't handle properly?
	else LOG(LOG_FILES,LOG_NORMAL)("file open command %X file %s",flags,name);

	DOS_PSP psp(dos.psp());
	uint16_t attr = 0;
	uint8_t devnum = DOS_FindDevice(name);
	bool device = (devnum != DOS_DEVICES);
	if(!device && DOS_GetFileAttr(name,&attr)) {
		//DON'T ALLOW directories to be opened. (skip test if file is device).
		if((attr & DOS_ATTR_DIRECTORY) || (attr & DOS_ATTR_VOLUME)){
			DOS_SetError(DOSERR_ACCESS_DENIED);
			return false;
		}
	}

	char fullname[DOS_PATHLENGTH];uint8_t drive;uint8_t i;
	/* First check if the name is correct */
	if (!DOS_MakeName(name,fullname,&drive)) return false;

#if defined(WIN32) && !(defined(__MINGW32__) && !defined(__MINGW64_VERSION_MAJOR))
# if !defined(OSFREE)
	if(Network_IsNetworkResource(name))
		return Network_OpenFile(name,flags,entry);
# endif
#endif
	uint8_t handle=255;		
	/* Check for a free file handle */
	for (i=0;i<DOS_FILES;i++) {
		if (!Files[i]) {
			handle=i;
			break;
		}
	}
	if (handle==255) {
		DOS_SetError(DOSERR_TOO_MANY_OPEN_FILES);
		return false;
	}
	/* We have a position in the main table now find one in the psp table */
	*entry = fcb?handle:psp.FindFreeFileEntry();

	if (*entry==0xff) {
		DOS_SetError(DOSERR_TOO_MANY_OPEN_FILES);
		return false;
	}
	bool exists=false;
	if (device) {
		if (Devices[devnum]->GetInformation() & DeviceInfoFlags::ExternalDevice)
			Files[handle] = new DOS_ExtDevice(*(DOS_ExtDevice*)Devices[devnum]);
		else
			Files[handle] = new DOS_Device(*Devices[devnum]);
	} else {
#if defined(OSFREE)
		/* in OSFREE mode, only drive Z: is permitted */
		if (drive != 25 && openfile_deny_non_z) {
			LOG(LOG_FILES,LOG_NORMAL)("OSFREE policy: access denied to drive %c -> %s",drive+'A',fullname);
			DOS_SetError(DOSERR_ACCESS_DENIED);
			return false;
		}
#endif

		uint16_t olderror=dos.errorcode;
		dos.errorcode=0;
		exists=Drives[drive]->FileOpen(&Files[handle],fullname,flags) || Drives[drive]->FileOpen(&Files[handle],upcase(fullname),flags);
		if (exists) Files[handle]->SetDrive(drive);
		else if (dos.errorcode==DOSERR_ACCESS_CODE_INVALID) return false;
		dos.errorcode=olderror;
	}
	if (exists || device) { 
		Files[handle]->AddRef();
		if(!fcb) psp.SetFileHandle(*entry,handle);
		Files[handle]->drive = drive;
		return true;
	} else {
		//Test if file exists, but opened in read-write mode (and writeprotected)
		if((((flags&3) != OPEN_READ) || (enable_share_exe && !strncmp(Drives[drive]->GetInfo(),"local directory ",16))) && Drives[drive]->FileExists(fullname))
			DOS_SetError(DOSERR_ACCESS_DENIED);
		else {
			if(!PathExists(name)) DOS_SetError(DOSERR_PATH_NOT_FOUND); 
			else DOS_SetError(DOSERR_FILE_NOT_FOUND);
		}
		return false;
	}
}

bool DOS_OpenFileExtended(char const * name, uint16_t flags, uint16_t createAttr, uint16_t action, uint16_t *entry, uint16_t* status) {
// FIXME: Not yet supported : Bit 12 of flags (FAT32 allow files up to 4GB instead of 2GB)
// FIXME: Not yet supported : Bit 13 of flags (int 0x24 on critical error)
// FIXME: Not yet supported : Bit 14 of flags (auto commit on every write)
	uint16_t result = 0;
	if (action==0) {
		// always fail setting
		DOS_SetError(DOSERR_FUNCTION_NUMBER_INVALID);
		return false;
	} else {
		if (((action & 0x0f)>2) || ((action & 0xf0)>0x10)) {
			// invalid action parameter
			DOS_SetError(DOSERR_FUNCTION_NUMBER_INVALID);
			return false;
		}
	}
	if (DOS_OpenFile(name, (uint8_t)(flags&0xff), entry)) {
		// File already exists
		switch (action & 0x0f) {
			case 0x00:		// failed
                DOS_CloseFile(*entry);
                DOS_SetError(DOSERR_FILE_ALREADY_EXISTS);
				return false;
			case 0x01:		// file open (already done)
				result = 1;
				break;
			case 0x02:		// replace
				DOS_CloseFile(*entry);
				if (!DOS_CreateFile(name, createAttr, entry)) return false;
				result = 3;
				break;
			default:
				DOS_SetError(DOSERR_FUNCTION_NUMBER_INVALID);
				E_Exit("DOS: OpenFileExtended: Unknown action.");
				break;
		}
	} else {
		// File doesn't exist
		if ((action & 0xf0)==0) {
			// uses error code from failed open
			return false;
		}
		// Create File
		if (!DOS_CreateFile(name, createAttr, entry)) {
			// uses error code from failed create
			return false;
		}
		result = 2;
	}
	// success
	*status = result;
	return true;
}

bool DOS_UnlinkFile(char const * const name) {
	char fullname[DOS_PATHLENGTH];uint8_t drive;
    // An existing device returns an access denied error
    if (log_fileio) {
        LOG(LOG_FILES, LOG_NORMAL)("Deleting file %s", name);
    }
    if (DOS_FindDevice(name) != DOS_DEVICES) {
		DOS_SetError(DOSERR_ACCESS_DENIED);
		return false;
	}
	if (!DOS_MakeName(name,fullname,&drive)) return false;

#if defined(OSFREE)
	/* in OSFREE mode, only drive Z: is permitted */
	if (drive != 25 && openfile_deny_non_z) {
		LOG(LOG_FILES,LOG_NORMAL)("OSFREE policy: access denied to drive %c -> %s",drive+'A',fullname);
		DOS_SetError(DOSERR_ACCESS_DENIED);
		return false;
	}
#endif

#if defined(WIN32) && !(defined(__MINGW32__) && !defined(__MINGW64_VERSION_MAJOR))
# if !defined(OSFREE)
    if (Network_IsNetworkResource(name)) return Network_UnlinkFile(name);
# endif
#endif

    /* A read-only file cannot be deleted. */
    if(!strchr(fullname, '*') && !strchr(fullname, '?')) { // Skip read-only checks for names including wildcards
        uint16_t attr = 0;
        if(DOS_GetFileAttr(name, &attr)) { // DOS_GetFileAttr() creates fullname itself so pass name to avoid double canonicalization
            if(attr & DOS_ATTR_READ_ONLY) {
                DOS_SetError(DOSERR_ACCESS_DENIED);
                return false;
            }
        }
    }

	if(Drives[drive]->FileUnlink(fullname)){
        reg_al = drive; // According to RBIL, AL seems to be drive of deleted file (Confirmed with PC-DOS 3.3, PC-DOS 7.0, MS-DOS 7.1)
        return true;
	} else if(uselfn&&!force_sfn&&(strchr(fullname, '*')||strchr(fullname, '?'))) { // Wildcard delete as used by MS-DOS 7+ "DEL *.*" in LFN mode
		char dir[DOS_PATHLENGTH], temp[DOS_PATHLENGTH], fname[DOS_PATHLENGTH], spath[DOS_PATHLENGTH], pattern[DOS_PATHLENGTH];
		if (!DOS_Canonicalize(name,fullname)||!strlen(fullname)) {
			DOS_SetError(DOSERR_PATH_NOT_FOUND);
			return false;
		}
		if (!strchr(name,'\"')||!DOS_GetSFNPath(("\""+std::string(fullname)+"\"").c_str(), fname, false))
			strcpy(fname, fullname);
		char * find_last=strrchr_dbcs(fname,'\\');
		if (!find_last) {
			dir[0]=0;
			strcpy(pattern, fname);
		} else {
			*find_last=0;
			strcpy(dir,fname);
			strcpy(pattern, find_last+1);
		}
		int k=0;
		for (int i=0;i<(int)strlen(pattern);i++)
			if (pattern[i]!='\"')
				pattern[k++]=pattern[i];
		pattern[k]=0;
		RealPt save_dta=dos.dta();
		dos.dta(dos.tables.tempdta);
		DOS_DTA dta(dos.dta());
		std::vector<std::string> cdirs;
		cdirs.clear();
		strcpy(spath, dir);
		if (!DOS_GetSFNPath(dir, spath, false)) strcpy(spath, dir);
		if (!strlen(spath)||spath[strlen(spath)-1]!='\\') strcat(spath, "\\");
		std::string pfull=std::string(spath)+std::string(pattern);
		int fbak=lfn_filefind_handle;
		lfn_filefind_handle=LFN_FILEFIND_INTERNAL;
		bool ret=DOS_FindFirst(((pfull.length()&&pfull[0]=='"'?"":"\"")+pfull+(pfull.length()&&pfull[pfull.length()-1]=='"'?"":"\"")).c_str(),0xffu & ~DOS_ATTR_VOLUME & ~DOS_ATTR_DIRECTORY);
		if (ret) do {
			char find_name[DOS_NAMELENGTH_ASCII],lfind_name[LFN_NAMELENGTH+1];
			uint16_t find_date,find_time;uint32_t find_size,find_hsize;uint8_t find_attr;
			dta.GetResult(find_name,lfind_name,find_size,find_hsize,find_date,find_time,find_attr);
			if (!(find_attr & DOS_ATTR_DIRECTORY)&&strlen(find_name)&&!strchr(find_name, '*')&&!strchr(find_name, '?')) {
				strcpy(temp, dir);
				if (strlen(temp)&&temp[strlen(temp)-1]!='\\') strcat(temp, "\\");
				strcat(temp, find_name);
				cdirs.emplace_back(std::string(temp));
			}
		} while ((ret=DOS_FindNext())==true);
		lfn_filefind_handle=fbak;
		bool removed=false;
		while (!cdirs.empty()) {
			if (DOS_UnlinkFile(cdirs.begin()->c_str()))
				removed=true;
			cdirs.erase(cdirs.begin());
		}
		dos.dta(save_dta);
        if(removed) {
            reg_al = drive; // According to RBIL, AL seems to be drive of deleted file (Confirmed with PC-DOS 3.3, PC-DOS 7.0, MS-DOS 7.1)
            return true;
        }
        else {
			if (dos.errorcode!=DOSERR_ACCESS_DENIED&&dos.errorcode!=DOSERR_WRITE_PROTECTED) DOS_SetError(DOSERR_FILE_NOT_FOUND);
			return false;
		}
	} else {
		if (dos.errorcode!=DOSERR_ACCESS_DENIED&&dos.errorcode!=DOSERR_WRITE_PROTECTED) DOS_SetError(DOSERR_FILE_NOT_FOUND);
		return false;
	}
}

bool DOS_GetFileAttr(char const * const name,uint16_t * attr) {
	char fullname[DOS_PATHLENGTH];uint8_t drive;
	if (!DOS_MakeName(name,fullname,&drive)) return false;
#if defined (WIN32)
	if (!control->SecureMode()&&dos_clipboard_device_access) {
        const char* find_last;
		find_last=strrchr_dbcs(fullname,'\\');
		if (find_last==NULL) find_last=fullname;
		else find_last++;
		if (!strcasecmp(find_last, *dos_clipboard_device_name?dos_clipboard_device_name:"CLIP$"))
			return true;
	}
#if !(defined(__MINGW32__) && !defined(__MINGW64_VERSION_MAJOR))
# if !defined(OSFREE)
    if (Network_IsNetworkResource(name)) {
		if (Network_GetFileAttr(name, attr)) {
			return true;
		} else {
			DOS_SetError(DOSERR_FILE_NOT_FOUND);
			return false;
		}
	}
# endif
#endif
#endif

	if (Drives[drive]->GetFileAttr(fullname,attr)) {
		return true;
	} else {
		DOS_SetError(DOSERR_FILE_NOT_FOUND);
		return false;
	}
}

unsigned long DOS_GetCompressedFileSize(char const* const name)
{
	char fullname[DOS_PATHLENGTH];
	uint8_t drive;
	if (!DOS_MakeName(name, fullname, &drive))
		return false;
	return Drives[drive]->GetCompressedSize(fullname);
}

#if defined (WIN32)
HANDLE DOS_CreateOpenFile(char const* const name)
{
	char fullname[DOS_PATHLENGTH];
	uint8_t drive;
	if (!DOS_MakeName(name, fullname, &drive))
		return INVALID_HANDLE_VALUE;

#if defined(OSFREE)
	/* in OSFREE mode, only drive Z: is permitted */
	if (drive != 25 && openfile_deny_non_z) {
		LOG(LOG_FILES,LOG_NORMAL)("OSFREE policy: access denied to drive %c -> %s",drive+'A',fullname);
		return INVALID_HANDLE_VALUE;
	}
#endif

	return Drives[drive]->CreateOpenFile(fullname);
}
#endif

bool DOS_SetFileAttr(char const * const name,uint16_t attr)
// returns false when using on cdrom (stonekeep)
{
	char fullname[DOS_PATHLENGTH];uint8_t drive;
	if (!DOS_MakeName(name,fullname,&drive)) return false;

#if defined(OSFREE)
	/* in OSFREE mode, only drive Z: is permitted */
	if (drive != 25 && openfile_deny_non_z) {
		LOG(LOG_FILES,LOG_NORMAL)("OSFREE policy: access denied to drive %c -> %s",drive+'A',fullname);
		DOS_SetError(DOSERR_ACCESS_DENIED);
		return false;
	}
#endif

	if (strncmp(Drives[drive]->GetInfo(),"CDRom ",6)==0 || strncmp(Drives[drive]->GetInfo(),"isoDrive ",9)==0) {
		DOS_SetError(DOSERR_ACCESS_DENIED);
		return false;
	}

	/* This function must prevent changing a file into a directory, volume label into a file, etc.
	 * Also Windows 95 setup likes to create WINBOOT.INI as a file and then chattr it into a directory for some stupid reason. */
	uint16_t old_attr;
#if defined(WIN32) && !(defined(__MINGW32__) && !defined(__MINGW64_VERSION_MAJOR))
# if !defined(OSFREE)
    if ((Network_IsNetworkResource(name)&&!Network_GetFileAttr(name,&old_attr))||(!Network_IsNetworkResource(name)&&!Drives[drive]->GetFileAttr(fullname,&old_attr)))
# endif
#else
	if (!Drives[drive]->GetFileAttr(fullname,&old_attr))
#endif
	{
		DOS_SetError(DOSERR_FILE_NOT_FOUND);
		return false;
	}

	if ((old_attr ^ attr) & DOS_ATTR_VOLUME) { /* change in volume label attribute */
		LOG(LOG_DOSMISC,LOG_WARN)("Attempted to change volume label attribute of '%s' with SetFileAttr",name);
		DOS_SetError(DOSERR_ACCESS_DENIED);
		return false;
	}

	if ((old_attr ^ attr) & DOS_ATTR_DIRECTORY) /* change in directory attribute (ex: Windows 95 SETUP.EXE vs WINBOOT.INI) */
		LOG(LOG_DOSMISC,LOG_WARN)("Attempted to change directory attribute of '%s' with SetFileAttr",name);

	/* define what cannot be changed */
	const uint16_t attr_mask = (DOS_ATTR_VOLUME|DOS_ATTR_DIRECTORY);

	attr = (attr & ~attr_mask) | (old_attr & attr_mask);

#if !defined(OSFREE)
# if defined(WIN32) && !(defined(__MINGW32__) && !defined(__MINGW64_VERSION_MAJOR))
    if (Network_IsNetworkResource(name)) return Network_SetFileAttr(name,attr);
# endif
#endif
	return Drives[drive]->SetFileAttr(fullname,attr);
}

bool DOS_Canonicalize(char const * const name,char * const big) {
//TODO Add Better support for devices and shit but will it be needed i doubt it :) 
	uint8_t drive;
	char fullname[DOS_PATHLENGTH];
	if (!DOS_MakeName(name,fullname,&drive)) return false;
#if !defined(OSFREE)
# if defined(WIN32) && !(defined(__MINGW32__) && !defined(__MINGW64_VERSION_MAJOR))
	if (Network_IsNetworkResource(name)) {
        strcpy(&big[0], name);
        return true;
    }
# endif
#endif
	big[0]=drive+'A';
	big[1]=':';
	big[2]='\\';
	strcpy(&big[3],fullname);
	return true;
}

#ifdef _MSC_VER
# define MIN(a,b) ((a) < (b) ? (a) : (b))
# define MAX(a,b) ((a) > (b) ? (a) : (b))
#else
# ifndef MIN
#  define MIN(a,b) std::min(a,b)
# endif
# ifndef MAX
#  define MAX(a,b) std::max(a,b)
# endif
#endif

/* Common routine to take larger allocation information (such as FAT32) and convert it to values
 * that are suitable for use with older DOS programs that pre-date FAT32 and partitions 2GB or larger. 
 * This is what Windows 95 OSR2 and higher do with FAT32 partitions anyway, as documented by Microsoft. */
bool DOS_CommonFAT32FAT16DiskSpaceConv(
		uint16_t * bytes,uint8_t * sectors,uint16_t * clusters,uint16_t * free,
		const uint32_t bytes32,const uint32_t sectors32,const uint32_t clusters32,const uint32_t free32) {
	uint32_t cdiv = 1;

	if (sectors32 > 128 || bytes32 > 0x8000)
		return false;

	/* This function is for the old API. It is necessary to adjust the values so that they never overflow
	 * 16-bit unsigned integers and never multiply out to a number greater than just under 2GB. Because
	 * old DOS programs use 32-bit signed integers for disk total/free and FAT12/FAT16 filesystem limitations. */
	/* NTS: Make sure (bytes per sector * sectors per cluster) is less than 0x10000, or else FORMAT.COM will
	 * crash with divide by zero or produce incorrect results when run with "FORMAT /S" */
	while ((clusters32 > 0xFFFFu || free32 > 0xFFFFu) && (sectors32 * cdiv) <= 64u && (bytes32 * sectors32 * cdiv) < 0x8000/*Needed for FORMAT.COM*/)
		cdiv *= 2u;

	/* The old API must never report more than just under 2GB for total and free */
	const uint32_t clust2gb = (uint32_t)0x7FFF8000ul / (uint32_t)bytes32 / (sectors32 * cdiv);

	*bytes = bytes32;
	*sectors = sectors32 * cdiv;
	*clusters = (uint16_t)MIN(MIN(clusters32 / cdiv,clust2gb),0xFFFFu);
	*free = (uint16_t)MIN(MIN(free32 / cdiv,clust2gb),0xFFFFu);
	return true;
}

bool DOS_GetFreeDiskSpace(uint8_t drive,uint16_t * bytes,uint8_t * sectors,uint16_t * clusters,uint16_t * free) {
	if (drive==0) drive=DOS_GetDefaultDrive();
	else drive--;
	if ((drive>=DOS_DRIVES) || (!Drives[drive])) {
		DOS_SetError(DOSERR_INVALID_DRIVE);
		return false;
	}

	{
		uint32_t bytes32,sectors32,clusters32,free32;
		if ((dos.version.major > 7 || (dos.version.major == 7 && dos.version.minor >= 10)) &&
			Drives[drive]->AllocationInfo32(&bytes32,&sectors32,&clusters32,&free32) &&
			DOS_CommonFAT32FAT16DiskSpaceConv(bytes,sectors,clusters,free,bytes32,sectors32,clusters32,free32))
			return true;
	}

	if (Drives[drive]->AllocationInfo(bytes,sectors,clusters,free))
		return true;

	return false;
}

bool DOS_GetFreeDiskSpace32(uint8_t drive,uint32_t * bytes,uint32_t * sectors,uint32_t * clusters,uint32_t * free) {
	if (drive==0) drive=DOS_GetDefaultDrive();
	else drive--;
	if ((drive>=DOS_DRIVES) || (!Drives[drive])) {
		DOS_SetError(DOSERR_INVALID_DRIVE);
		return false;
	}

	if ((dos.version.major > 7 || (dos.version.major == 7 && dos.version.minor >= 10)) && Drives[drive]->AllocationInfo32(bytes,sectors,clusters,free))
		return true;

	{
		uint8_t sectors8;
		uint16_t bytes16,clusters16,free16;
		if (Drives[drive]->AllocationInfo(&bytes16,&sectors8,&clusters16,&free16)) {
			*free = free16;
			*bytes = bytes16;
			*sectors = sectors8;
			*clusters = clusters16;
			return true;
		}
	}

	return false;
}

bool DOS_DuplicateEntry(uint16_t entry,uint16_t * newentry) {
	// Don't duplicate console handles
/*	if (entry<=STDPRN) {
		*newentry = entry;
		return true;
	};
*/	
	uint8_t handle=RealHandle(entry);
	if (handle>=DOS_FILES) {
		DOS_SetError(DOSERR_INVALID_HANDLE);
		return false;
	}
	if (!Files[handle] || !Files[handle]->IsOpen()) {
		DOS_SetError(DOSERR_INVALID_HANDLE);
		return false;
	}
	DOS_PSP psp(dos.psp());
	*newentry = psp.FindFreeFileEntry();
	if (*newentry==0xff) {
		DOS_SetError(DOSERR_TOO_MANY_OPEN_FILES);
		return false;
	}
	Files[handle]->AddRef();	
	psp.SetFileHandle(*newentry,handle);
	return true;
}

bool DOS_ForceDuplicateEntry(uint16_t entry,uint16_t newentry) {
	if(entry == newentry) {
		DOS_SetError(DOSERR_INVALID_HANDLE);
		return false;
	}
	uint8_t orig = RealHandle(entry);
	if (orig >= DOS_FILES) {
		DOS_SetError(DOSERR_INVALID_HANDLE);
		return false;
	}
	if (!Files[orig] || !Files[orig]->IsOpen()) {
		DOS_SetError(DOSERR_INVALID_HANDLE);
		return false;
	}
	uint8_t newone = RealHandle(newentry);
	if (newone < DOS_FILES && Files[newone]) {
		DOS_CloseFile(newentry);
	}
	DOS_PSP psp(dos.psp());
	Files[orig]->AddRef();
	psp.SetFileHandle(newentry,orig);
	return true;
}

void initRand() {
#ifdef WIN32
    srand(GetTickCount());
#else
    struct timespec ts;
    unsigned theTick = 0U;
    clock_gettime( CLOCK_REALTIME, &ts );
    theTick  = ts.tv_nsec / 1000000;
    theTick += ts.tv_sec * 1000;
    srand(theTick);
#endif
}

bool DOS_CreateTempFile(char * const name,uint16_t * entry) {
	size_t namelen=strlen(name);
	char * tempname=name+namelen;
	if (namelen==0) {
		// temp file created in root directory
		tempname[0]='\\';
		tempname++;
	} else {
		if (!check_last_split_char(name, namelen, '\\') && (name[namelen-1]!='/')) {
			tempname[0]='\\';
			tempname++;
		}
	}
	uint16_t olderror=dos.errorcode;
	dos.errorcode=0;
	/* add random crap to the end of the name and try to open */
	initRand();
	bool cont;
	do {
		cont=false;
		uint32_t i;
		for (i=0;i<8;i++) {
			tempname[i]=(rand()%26)+'A';
		}
		tempname[8]=0;
		//if (DOS_FileExists(name)) {cont=true;continue;} // FIXME: Check name uniqueness
	} while (cont || DOS_FileExists(name));
	DOS_CreateFile(name,0,entry);
	if (dos.errorcode) return false;
	dos.errorcode=olderror;
	return true;
}

char DOS_ToUpper(char c) {
	unsigned char uc = *reinterpret_cast<unsigned char*>(&c);
	if (uc > 0x60 && uc < 0x7B) uc -= 0x20;
	else if (uc > 0x7F && uc < 0xA5) {
		const unsigned char t[0x25] = { 
			0x00, 0x9a, 0x45, 0x41, 0x8E, 0x41, 0x8F, 0x80, 0x45, 0x45, 0x45, 0x49, 0x49, 0x49, 0x00, 0x00,
			0x00, 0x92, 0x00, 0x4F, 0x99, 0x4F, 0x55, 0x55, 0x59, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		0x41, 0x49, 0x4F, 0x55, 0xA5};
			if (t[uc - 0x80]) uc = t[uc-0x80];
	}
	char sc = *reinterpret_cast<char*>(&uc);
	return sc;
}

#define FCB_SEP ":;,=+"
#define ILLEGAL ":.;,=+ \t/\"[]<>|"

static bool isvalid(const char in){
	const char ill[]=ILLEGAL;    
	return (uint8_t(in)>0x1F) && (!strchr(ill,in));
}

#define PARSE_SEP_STOP          0x01
#define PARSE_DFLT_DRIVE        0x02
#define PARSE_BLNK_FNAME        0x04
#define PARSE_BLNK_FEXT         0x08

#define PARSE_RET_NOWILD        0
#define PARSE_RET_WILD          1
#define PARSE_RET_BADDRIVE      0xff

uint8_t FCB_Parsename(uint16_t seg,uint16_t offset,uint8_t parser ,char *string, uint8_t *change) {
    const char* string_begin = string;
	uint8_t ret=0;
	if (!(parser & PARSE_DFLT_DRIVE)) {
		// default drive forced, this intentionally invalidates an extended FCB
		mem_writeb(PhysMake(seg,offset),0);
	}
	DOS_FCB fcb(seg,offset,false);	// always a non-extended FCB
	bool hasdrive,hasname,hasext,finished;
	hasdrive=hasname=hasext=finished=false;
	Bitu index=0;
	uint8_t fill=' ';
/* First get the old data from the fcb */
#ifdef _MSC_VER
#pragma pack (1)
#endif
	union {
		struct {
			char drive[2];
			char name[9];
			char ext[4];
		} GCC_ATTRIBUTE (packed) part;
		char full[DOS_FCBNAME];
	} fcb_name;
#ifdef _MSC_VER
#pragma pack()
#endif
	/* Get the old information from the previous fcb */
	fcb.GetName(fcb_name.full);
	fcb_name.part.drive[0]-='A'-1;fcb_name.part.drive[1]=0;
	fcb_name.part.name[8]=0;fcb_name.part.ext[3]=0;
	/* strip leading spaces */
	while((*string==' ')||(*string=='\t')) string++;

	/* Strip of the leading separator */
	if((parser & PARSE_SEP_STOP) && *string) {
		char sep[] = FCB_SEP;char a[2];
		a[0] = *string;a[1] = '\0';
		if (strcspn(a,sep) == 0) string++;
	} 

	/* Skip following spaces as well */
	while((*string==' ')||(*string=='\t')) string++;

	/* Check for a drive */
	if (string[1]==':') {
		unsigned char d = *reinterpret_cast<unsigned char*>(&string[0]);
		if (!isvalid(ascii_toupper(d))) {string += 2; goto savefcb;} //TODO check (for ret value)
		fcb_name.part.drive[0]=0;
		hasdrive=true;
		if (isalpha(d) && Drives[ascii_toupper(d)-'A']) { //Floppies under dos always exist, but don't bother with that at this level
			; //THIS* was here
		} else ret=0xff;
		fcb_name.part.drive[0]=DOS_ToUpper(string[0])-'A'+1; //Always do THIS* and continue parsing, just return the right code
		string+=2;
	}

	/* Check for extension only file names */
	if (string[0] == '.') {string++;goto checkext;}

	/* do nothing if not a valid name */
	if(!isvalid(string[0])) goto savefcb;

	hasname=true;finished=false;fill=' ';index=0;
	/* Copy the name */	
	while (true) {
		unsigned char nc = *reinterpret_cast<unsigned char*>(&string[0]);
		if ((IS_PC98_ARCH && shiftjis_lead_byte(nc)) || (isDBCSCP() && isKanji1(nc))) {
                /* Shift-JIS is NOT ASCII and SHOULD NOT be converted to uppercase like ASCII */
                fcb_name.part.name[index]=(char)nc;
                string++;
                index++;
                if (index >= 8) break;

                /* should be trailing byte of Shift-JIS */
                if (nc < 32 || nc >= 127) continue;

                fcb_name.part.name[index]=(char)nc;
            }
		else
		{
			char ncs = (char)ascii_toupper(nc); //Should use DOS_ToUpper, but then more calls need to be changed.
			if (ncs == '*') { //Handle *
				fill = '?';
				ncs = '?';
			}
			if (ncs == '?' && !ret && index < 8) ret = 1; //Don't override bad drive
			if (!isvalid(ncs)) { //Fill up the name.
				while(index < 8) 
					fcb_name.part.name[index++] = (char)fill;
				break;
			}
			if (index < 8) { 
				fcb_name.part.name[index++] = (char)((fill == '?')?fill:ncs);
			}
		}
		string++;
	}
	if (!(string[0]=='.')) goto savefcb;
	string++;
checkext:
	/* Copy the extension */
	hasext=true;finished=false;fill=' ';index=0;
	while (true) {
		unsigned char nc = *reinterpret_cast<unsigned char*>(&string[0]);
		if ((IS_PC98_ARCH && shiftjis_lead_byte(nc)) || (isDBCSCP() && isKanji1(nc))) {
                /* DBCS is NOT ASCII and SHOULD NOT be converted to uppercase like ASCII */
                fcb_name.part.ext[index]=(char)nc;
                string++;
                index++;
                if (index >= 3) break;

                /* should be trailing byte of DBCS character */
                if (nc < 32u || nc >= 127u) continue;

                fcb_name.part.ext[index]=(char)nc;
            }
		else
		{
			char ncs = (char)ascii_toupper(nc);
			if (ncs == '*') { //Handle *
				fill = '?';
				ncs = '?';
			}
			if (ncs == '?' && !ret && index < 3) ret = 1;
			if (!isvalid(ncs)) { //Fill up the name.
				while(index < 3) 
					fcb_name.part.ext[index++] = (char)fill;
				break;
			}
			if (index < 3) { 
				fcb_name.part.ext[index++] = (char)((fill=='?')?fill:ncs);
			}
		}
		string++;
	}
savefcb:
	if (!hasdrive && !(parser & PARSE_DFLT_DRIVE)) fcb_name.part.drive[0] = 0;
	if (!hasname && !(parser & PARSE_BLNK_FNAME)) strcpy(fcb_name.part.name,"        ");
	if (!hasext && !(parser & PARSE_BLNK_FEXT)) strcpy(fcb_name.part.ext,"   ");
	fcb.SetName((unsigned char)fcb_name.part.drive[0],fcb_name.part.name,fcb_name.part.ext);
	fcb.ClearBlockRecsize(); //Undocumented bonus work.
	*change=(uint8_t)(string-string_begin);
	return ret;
}

static void DTAExtendNameVolumeLabel(const char* const name, char* const filename, char* const ext) {
    size_t i,s;

    i=0;
    s=0;
    while (i < 8 && name[s] != 0) filename[i++] = name[s++];
    while (i < 8) filename[i++] = ' ';

    i=0;
    while (i < 3 && name[s] != 0) ext[i++] = name[s++];
    while (i < 3) ext[i++] = ' ';
}

void DTAExtendName(char * const name,char * const filename,char * const ext) {
	char * find=strchr(name,'.');
	if (find && find!=name) {
		strcpy(ext,find+1);
		*find=0;
	} else ext[0]=0;
	strcpy(filename,name);
	size_t i;
	for (i=strlen(name);i<8;i++) filename[i]=' ';
	filename[8]=0;
	for (i=strlen(ext);i<3;i++) ext[i]=' ';
	ext[3]=0;
}

static void SaveFindResult(DOS_FCB & find_fcb) {
	DOS_DTA find_dta(dos.tables.tempdta);
    char name[DOS_NAMELENGTH_ASCII],lname[LFN_NAMELENGTH+1];
    uint32_t size,hsize;uint16_t date;uint16_t time;uint8_t attr;uint8_t drive;
	char file_name[9];char ext[4];
	find_dta.GetResult(name,lname,size,hsize,date,time,attr);
	drive=find_fcb.GetDrive()+1;
	uint8_t find_attr = DOS_ATTR_ARCHIVE;
	find_fcb.GetAttr(find_attr); /* Gets search attributes if extended */
	/* Create a correct file and extension */
    if (attr & DOS_ATTR_VOLUME)
        DTAExtendNameVolumeLabel(name,file_name,ext);
    else
        DTAExtendName(name,file_name,ext);	

    DOS_FCB fcb(RealSeg(dos.dta()),RealOff(dos.dta()));//TODO
	fcb.Create(find_fcb.Extended());
	fcb.SetName(drive,file_name,ext);
	fcb.SetAttr(find_attr);      /* Only adds attribute if fcb is extended */
	fcb.SetResult(size,date,time,attr);
}

bool DOS_FCBCreate(uint16_t seg,uint16_t offset) { 
	DOS_FCB fcb(seg,offset);
	char shortname[DOS_FCBNAME];uint16_t handle;
	uint8_t attr = DOS_ATTR_ARCHIVE;
	fcb.GetAttr(attr);
	if (!attr) attr = DOS_ATTR_ARCHIVE; //Better safe than sorry 

    if (attr & DOS_ATTR_VOLUME) {
	    fcb.GetVolumeName(shortname);
        return Drives[fcb.GetDrive()]->FileCreate(NULL,shortname,attr);
    }

	fcb.GetName(shortname);
	if (!DOS_CreateFile(shortname,attr,&handle,true)) return false;
	fcb.FileOpen((uint8_t)handle);
	return true;
}

static bool FCBFindFirst(uint16_t seg,uint16_t offset,bool fcb_search);

bool DOS_FCBOpen(uint16_t seg,uint16_t offset) { 
	DOS_FCB fcb(seg,offset);
	char shortname[DOS_FCBNAME];uint16_t handle;
	fcb.GetName(shortname);

	/* Search for file if name has wildcards */
	if (strpbrk(shortname,"*?")) {
		LOG(LOG_FCB,LOG_WARN)("Wildcards in filename");
		/* Not an FCB search: MS-DOS leaves the name of the FCB it opens as the program wrote it, and its DTA alone */
		if (!FCBFindFirst(seg,offset,false)) {
			fcb.SetSeqData(0xff,0);
			return false;
		}
		DOS_DTA find_dta(dos.tables.tempdta);
		DOS_FCB find_fcb(RealSeg(dos.tables.tempdta),RealOff(dos.tables.tempdta));
		char name[DOS_NAMELENGTH_ASCII],lname[LFN_NAMELENGTH+1],file_name[9],ext[4];
		uint32_t size,hsize;uint16_t date,time;uint8_t attr;
		find_dta.GetResult(name,lname,size,hsize,date,time,attr);
		DTAExtendName(name,file_name,ext);
		find_fcb.SetName(fcb.GetDrive()+1,file_name,ext);
		find_fcb.GetName(shortname);
	}

	/* First check if the name is correct */
	uint8_t drive;
	char fullname[DOS_PATHLENGTH];
	if (!DOS_MakeName(shortname,fullname,&drive)) {
		fcb.SetSeqData(0xff,0);
		return false;
	}
	
	/* Check, if file is already opened */
	for (uint8_t i = 0;i < DOS_FILES;i++) {
		if (Files[i] && Files[i]->IsOpen() && Files[i]->IsName(fullname)) {
			Files[i]->AddRef();
			fcb.FileOpen(i);
			return true;
		}
	}
	
	if (!DOS_OpenFile(shortname,OPEN_READWRITE,&handle,true)) {
		fcb.SetSeqData(0xff,0);
		return false;
	}
	fcb.FileOpen((uint8_t)handle);
	return true;
}

bool DOS_FCBClose(uint16_t seg,uint16_t offset) {
	DOS_FCB fcb(seg,offset);
	if(!fcb.Valid()) return false;
	uint8_t fhandle;
	fcb.FileClose(fhandle);
	if (fhandle == 0xff || fhandle < 3 || fhandle >= DOS_FILES || !Files[fhandle] || !Files[fhandle]->IsOpen()) {
		return false;
	}
	DOS_CloseFile(fhandle,true);
	return true;
}

/* An FCB search runs in the temporary DTA and waits in the program's FCB, as in MS-DOS. The
 * temporary DTA is also where the path lookups of the long name calls, the FCB rename and the
 * shell search, and where any other FCB search runs. */
static void SaveFindSearch(DOS_FCB & find_fcb) {
	DOS_DTA find_dta(dos.tables.tempdta);
	uint8_t search[DOS_DTA::SEARCH_SIZE];
	find_dta.GetBlock(search,sizeof(search));
	find_fcb.SetSearch(search);
}

static bool FCBFindFirst(uint16_t seg,uint16_t offset,bool fcb_search) {
	DOS_FCB fcb(seg,offset);
	RealPt old_dta=dos.dta();dos.dta(dos.tables.tempdta);
	char name[DOS_FCBNAME];fcb.GetName(name);
	uint8_t attr = DOS_ATTR_ARCHIVE;
	fcb.GetAttr(attr); /* Gets search attributes if extended */
	bool ret=DOS_FindFirst(name,attr,true);
	dos.dta(old_dta);
	if (ret && fcb_search) {
		SaveFindSearch(fcb);
		SaveFindResult(fcb);
	}
	return ret;
}

bool DOS_FCBFindFirst(uint16_t seg,uint16_t offset) {
	return FCBFindFirst(seg,offset,true);
}

bool DOS_FCBFindNext(uint16_t seg,uint16_t offset) {
	DOS_FCB fcb(seg,offset);
	DOS_DTA find_dta(dos.tables.tempdta);
	uint8_t search[DOS_DTA::SEARCH_SIZE];
	/* The bytes are the program's: a drive that is not there names no search */
	if (!fcb.GetSearch(search) || search[0]>DOS_DRIVES || !Drives[search[0]-1u]) {
		DOS_SetError(DOSERR_NO_MORE_FILES);
		return false;
	}
	find_dta.SetBlock(search,sizeof(search));
	RealPt old_dta=dos.dta();dos.dta(dos.tables.tempdta);
	bool ret=DOS_FindNext();
	dos.dta(old_dta);
	if (ret) {
		SaveFindSearch(fcb);
		SaveFindResult(fcb);
	}
	return ret;
}

uint8_t DOS_FCBRead(uint16_t seg,uint16_t offset,uint16_t recno) {
	DOS_FCB fcb(seg,offset);
	uint8_t fhandle,cur_rec;uint16_t cur_block,rec_size;
	fcb.GetSeqData(fhandle,rec_size);
	if (fhandle == 0xff || fhandle < 3 || fhandle >= DOS_FILES || !Files[fhandle] || !Files[fhandle]->IsOpen()) {
		if (!DOS_FCBOpen(seg,offset)) return FCB_READ_NODATA;
		LOG(LOG_FCB,LOG_WARN)("Reopened closed FCB");
		fcb.GetSeqData(fhandle,rec_size);
	}
	if (rec_size == 0) {
		rec_size = 128;
		fcb.SetSeqData(fhandle,rec_size);
	}
	fcb.GetRecord(cur_block,cur_rec);
	uint32_t pos=((cur_block*128u)+cur_rec)*rec_size;
	if (!DOS_SeekFile(fhandle,&pos,DOS_SEEK_SET,true)) return FCB_READ_NODATA; 
	uint16_t toread=rec_size;
	if (!DOS_ReadFile(fhandle,dos_copybuf,&toread,true)) return FCB_READ_NODATA;
	if (toread==0) return FCB_READ_NODATA;
	if (toread < rec_size) { //Zero pad copybuffer to rec_size
		Bitu i = toread;
		while(i < rec_size) dos_copybuf[i++] = 0;
	}
	MEM_BlockWrite(Real2Phys(dos.dta())+(PhysPt)(recno*rec_size),dos_copybuf,rec_size);
	if (++cur_rec>127u) { cur_block++;cur_rec=0; }
	fcb.SetRecord(cur_block,cur_rec);
	if (toread==rec_size) return FCB_SUCCESS;
	return FCB_READ_PARTIAL;
}

uint8_t DOS_FCBWrite(uint16_t seg,uint16_t offset,uint16_t recno) {
	DOS_FCB fcb(seg,offset);
	uint8_t fhandle,cur_rec;uint16_t cur_block,rec_size;
	fcb.GetSeqData(fhandle,rec_size);
	if (fhandle == 0xff || fhandle < 3 || fhandle >= DOS_FILES || !Files[fhandle] || !Files[fhandle]->IsOpen()) {
		if (!DOS_FCBOpen(seg,offset)) return FCB_ERR_WRITE;
		LOG(LOG_FCB,LOG_WARN)("Reopened closed FCB");
		fcb.GetSeqData(fhandle,rec_size);
	}
	if (rec_size == 0) {
		rec_size = 128;
		fcb.SetSeqData(fhandle,rec_size);
	}
	fcb.GetRecord(cur_block,cur_rec);
	uint32_t pos=((cur_block*128u)+cur_rec)*rec_size;
	if (!DOS_SeekFile(fhandle,&pos,DOS_SEEK_SET,true)) return FCB_ERR_WRITE; 
	MEM_BlockRead(Real2Phys(dos.dta())+(PhysPt)(recno*rec_size),dos_copybuf,rec_size);
	uint16_t towrite=rec_size;
	if (!DOS_WriteFile(fhandle,dos_copybuf,&towrite,true)) return FCB_ERR_WRITE;
	uint32_t size;uint16_t date,time;
	fcb.GetSizeDateTime(size,date,time);
	if (pos+towrite>size) size=pos+towrite;

    reg_ax = 0; /* INT1Ah AX=0h Get System time */
    CALLBACK_RunRealInt(0x1a);
    if(reg_al) DOS_AddDays(reg_al); /* Consume midnight flag */

    uint64_t ticks = ((uint64_t)reg_cx << 16) | reg_dx;
    uint64_t biostime = (uint64_t)((100.0 / ((double)PIT_TICK_RATE / 65536.0)) * (double)ticks);

    uint16_t hour, min, sec;
    biostime /= 100;
    sec = (uint16_t)(biostime % 60);
    biostime /= 60;
    min = (uint16_t)(biostime % 60);
    biostime /= 60;
    hour = (uint16_t)(biostime % 24);

    date = DOS_PackDate(dos.date.year, dos.date.month, dos.date.day);
    time = DOS_PackTime(hour,min,sec);
	Files[fhandle]->time = time;
	Files[fhandle]->date = date;
	fcb.SetSizeDateTime(size,date,time);
	if (++cur_rec>127u) { cur_block++;cur_rec=0; }	
	fcb.SetRecord(cur_block,cur_rec);
	return FCB_SUCCESS;
}

uint8_t DOS_FCBIncreaseSize(uint16_t seg,uint16_t offset) {
	DOS_FCB fcb(seg,offset);
	uint8_t fhandle,cur_rec;uint16_t cur_block,rec_size;
	fcb.GetSeqData(fhandle,rec_size);
	if (fhandle == 0xff || fhandle < 3 || fhandle >= DOS_FILES || !Files[fhandle] || !Files[fhandle]->IsOpen()) {
		if (!DOS_FCBOpen(seg,offset)) return FCB_ERR_WRITE;
		fcb.GetSeqData(fhandle,rec_size);
	}
	fcb.GetRecord(cur_block,cur_rec);
	uint32_t pos=((cur_block*128u)+cur_rec)*rec_size;
	if (!DOS_SeekFile(fhandle,&pos,DOS_SEEK_SET,true)) return FCB_ERR_WRITE; 
	uint16_t towrite=0;
	if (!DOS_WriteFile(fhandle,dos_copybuf,&towrite,true)) return FCB_ERR_WRITE;
	uint32_t size;uint16_t date,time;
	fcb.GetSizeDateTime(size,date,time);
	if (pos+towrite>size) size=pos+towrite;

    reg_ax = 0; /* INT1Ah AX=0h Get System time */
    CALLBACK_RunRealInt(0x1a);
    if(reg_al) DOS_AddDays(reg_al); /* Consume midnight flag */

    uint64_t ticks = ((uint64_t)reg_cx << 16) | reg_dx;
    uint64_t biostime = (uint64_t)((100.0 / ((double)PIT_TICK_RATE / 65536.0)) * (double)ticks);

    uint16_t hour, min, sec;
    biostime /= 100;
    sec = (uint16_t)(biostime % 60);
    biostime /= 60;
    min = (uint16_t)(biostime % 60);
    biostime /= 60;
    hour = (uint16_t)(biostime % 24);

    date = DOS_PackDate(dos.date.year, dos.date.month, dos.date.day);
    time = DOS_PackTime(hour,min,sec);
	Files[fhandle]->time = time;
	Files[fhandle]->date = date;
	fcb.SetSizeDateTime(size,date,time);
	fcb.SetRecord(cur_block,cur_rec);
	return FCB_SUCCESS;
}

uint8_t DOS_FCBRandomRead(uint16_t seg,uint16_t offset,uint16_t * numRec,bool restore) {
/* if restore is true :random read else random block read.
 * random read updates old block and old record to reflect the random data
 * before the read!!!!!!!!! and the random data is not updated! (user must do this)
 * Random block read updates these fields to reflect the state after the read!
 */
	DOS_FCB fcb(seg,offset);
	uint32_t random;
	uint16_t old_block=0;
	uint8_t old_rec=0;
	uint8_t error=0;
	uint16_t count;

	/* Set the correct record from the random data */
	fcb.GetRandom(random);
	fcb.SetRecord((uint16_t)(random / 128u),(uint8_t)(random & 127u));
	if (restore) fcb.GetRecord(old_block,old_rec);//store this for after the read.
	// Read records
	for (count=0; count<*numRec; count++) {
		error = DOS_FCBRead(seg,offset,count);
		if (error!=FCB_SUCCESS) break;
	}
	if (error==FCB_READ_PARTIAL) count++;	//partial read counts
	*numRec=count;
	uint16_t new_block;uint8_t new_rec;
	fcb.GetRecord(new_block,new_rec);
	if (restore) fcb.SetRecord(old_block,old_rec);
	/* Update the random record pointer with new position only when restore is false*/
	if(!restore) fcb.SetRandom(new_block*128u+new_rec); 
	return error;
}

uint8_t DOS_FCBRandomWrite(uint16_t seg,uint16_t offset,uint16_t * numRec,bool restore) {
/* see FCB_RandomRead */
	DOS_FCB fcb(seg,offset);
	uint32_t random;
	uint16_t old_block=0;
	uint8_t old_rec=0;
	uint8_t error=0;

	/* Set the correct record from the random data */
	fcb.GetRandom(random);
	fcb.SetRecord((uint16_t)(random / 128u),(uint8_t)(random & 127u));
	if (restore) fcb.GetRecord(old_block,old_rec);
	if (*numRec > 0) {
		uint16_t count;
		/* Write records */
		for (count=0; count<*numRec; count++) {
			error = DOS_FCBWrite(seg,offset,count);// dos_fcbwrite return 0 false when true...
			if (error!=FCB_SUCCESS) break;
		}
		*numRec=count;
	} else {
		DOS_FCBIncreaseSize(seg,offset);
	}
	uint16_t new_block;uint8_t new_rec;
	fcb.GetRecord(new_block,new_rec);
	if (restore) fcb.SetRecord(old_block,old_rec);
	/* Update the random record pointer with new position only when restore is false */
	if (!restore) fcb.SetRandom(new_block*128u+new_rec); 
	return error;
}

bool DOS_FCBGetFileSize(uint16_t seg,uint16_t offset) {
	char shortname[DOS_PATHLENGTH];uint16_t entry;
	DOS_FCB fcb(seg,offset);
	fcb.GetName(shortname);
	if (!DOS_OpenFile(shortname,OPEN_READ,&entry,true)) return false;
	uint32_t size = 0;
	Files[entry]->Seek(&size,DOS_SEEK_END);
	DOS_CloseFile(entry,true);

	uint8_t handle; uint16_t rec_size;
	fcb.GetSeqData(handle,rec_size);
	if (rec_size == 0) rec_size = 128; //Use default if missing.

	uint32_t random=(size/rec_size);
	if (size % rec_size) random++;
	fcb.SetRandom(random);
	return true;
}

/* An FCB's eight and three name bytes as a name: each field's padding dropped, the dot only before
 * an extension. A space inside a field is part of the name, as in DOS (FOO     T X is FOO.T X),
 * which DOS_MakeName keeps with long file names on too. */
static void DOS_FCBNameJoin(const char * name8,const char * ext3,char * out) {
	size_t name_len=8, ext_len=3;
	while (name_len && name8[name_len-1]==' ') name_len--;
	while (ext_len && ext3[ext_len-1]==' ') ext_len--;
	memcpy(out,name8,name_len);
	out+=name_len;
	if (ext_len) {
		*out++='.';
		memcpy(out,ext3,ext_len);
		out+=ext_len;
	}
	*out=0;
}

bool DOS_FCBDeleteFile(uint16_t seg,uint16_t offset){
/* Special case: ????????.??? and DOS_ATTR_VOLUME */
    {
        DOS_FCB fcb(seg,offset);
        uint8_t attr = 0;
        fcb.GetAttr(attr);
        uint8_t drive = fcb.GetDrive();
        std::string label = Drives[drive]->GetLabel();

        if (attr & DOS_ATTR_VOLUME) {
        char shortname[DOS_FCBNAME];
            fcb.GetVolumeName(shortname);

            if (!strcmp(shortname,"???????????")) {
                if (!label.empty()) {
                    Drives[drive]->SetLabel("",false,true);
                    LOG(LOG_DOSMISC,LOG_NORMAL)("FCB delete volume label");
                    return true;
                }
            }
            else {
                /* MS-DOS 6.22 LABEL.EXE will explicitly request to delete the volume label by the volume label not ????????.???? */
                if (!label.empty()) {
                    while (label.length() < 11) label += ' ';
                    if (!memcmp(label.c_str(),shortname,11)) {
                        Drives[drive]->SetLabel("",false,true);
                        LOG(LOG_DOSMISC,LOG_NORMAL)("FCB delete volume label deleted");
                        return true;
                    }
                }
            }

            LOG(LOG_DOSMISC,LOG_NORMAL)("FCB delete volume label not found (current='%s' asking='%s')",label.c_str(),shortname);
            DOS_SetError(DOSERR_FILE_NOT_FOUND); // right?
            return false;
        }
    }

/** FCB DELETE honours wildcards. it will return true if one or more
 * files get deleted. 
 * To get this: the dta is set to temporary dta in which found files are
 * stored. This can not be the tempdta as that one is used by fcbfindfirst
 */
    RealPt old_dta = dos.dta(); dos.dta(dos.tables.tempdta_fcbdelete);
    RealPt new_dta = dos.dta();
    bool nextfile = false;
    bool return_value = false;
    DOS_FCB find_fcb(seg, offset);
    char name[DOS_FCBNAME];
    find_fcb.GetName(name);
    uint8_t attr = DOS_ATTR_ARCHIVE;
    find_fcb.GetAttr(attr); /* Gets search attributes if extended */
    nextfile = DOS_FindFirst(name, attr, true);
    DOS_FCB fcb(RealSeg(new_dta), RealOff(new_dta) + 1);
    while(nextfile) {
        char name[DOS_NAMELENGTH_ASCII], lname[LFN_NAMELENGTH+1];
        uint32_t size, hsize;
        uint16_t date, time;
        uint8_t file_attr;
        DOS_DTA find_dta(dos.tables.tempdta_fcbdelete);
        find_dta.GetResult(name, lname, size, hsize, date, time, file_attr);

        char source_basename[DOS_NAMELENGTH_ASCII];
        strcpy(source_basename, name);

        char file_name[9];
        char ext[4];
        DTAExtendName(name, file_name, ext);

        char shortname[DOS_NAMELENGTH_ASCII];
        DOS_FCBNameJoin(file_name, ext, shortname);

        //LOG_MSG("FCB delete found='%s'", shortname);

        bool res = DOS_UnlinkFile(shortname);

        //LOG_MSG("FCB delete unlink='%s' result=%d", shortname, res);

        if(!return_value && res) return_value = true; //at least one file deleted
        nextfile = DOS_FindNext();
    }

    dos.dta(old_dta);  /*Restore dta */
    return return_value;
}

char* trimString(char* str);

bool DOS_FCBRenameFile(uint16_t seg, uint16_t offset) {
    DOS_FCB fcbold(seg, offset);
    DOS_FCB fcbnew(seg, offset);
    fcbnew.SetPtPhys(fcbnew.GetPtPhys() + 0x10u);//HACK: FCB NEW memory offset is affected by whether FCB OLD is extended
    if(!fcbold.Valid()) return false;
    char oldname[DOS_FCBNAME];
    char newname[DOS_FCBNAME];
    fcbold.GetName(oldname); fcbnew.GetName(newname);

    {
        uint8_t drive = fcbold.GetDrive();
        std::string label = Drives[drive]->GetLabel();
        uint8_t attr = 0;

        fcbold.GetAttr(attr);
        /* According to RBIL and confirmed with SETLABEL.ASM in DOSLIB2, you can rename a volume label dirent as well with this function */
        if(attr & DOS_ATTR_VOLUME) {
            fcbold.GetVolumeName(oldname);
            fcbnew.GetVolumeName(newname);

            for(unsigned int i = 0; i < 11; i++)
                oldname[i] = toupper(oldname[i]);

            trimString(oldname);
            trimString(newname);

            if(!label.empty()) {
                if(!strcmp(oldname, "???????????") || label == oldname) {
                    Drives[drive]->SetLabel(newname, false, true);
                    LOG(LOG_DOSMISC, LOG_NORMAL)("FCB rename volume label to '%s' from '%s'", newname, oldname);
                    return true;
                }
                else {
                    LOG(LOG_DOSMISC, LOG_NORMAL)("FCB rename volume label rejected, does not match current label '%s' from '%s'", newname, oldname);
                    DOS_SetError(DOSERR_FILE_NOT_FOUND); // right?
                    return false;
                }
            }
            else {
                LOG(LOG_DOSMISC, LOG_NORMAL)("FCB rename volume label rejected, no label set");
                DOS_SetError(DOSERR_FILE_NOT_FOUND); // right?
                return false;
            }
        }
    }

    /* Check, if sourcefile is still open. This was possible in DOS, but modern oses don't like this */
    uint8_t drive; char fullname[DOS_PATHLENGTH];
    if(!DOS_MakeName(oldname, fullname, &drive)) return false;

    RealPt old_dta = dos.dta();
    dos.dta(dos.tables.tempdta); // Use a private DTA for the rename search
    uint8_t find_attr = DOS_ATTR_ARCHIVE;
    fcbold.GetAttr(find_attr);
    bool ret = DOS_FindFirst(oldname, find_attr, true);
    if(!ret) {
        dos.dta(old_dta);
        return false;
    }

    while(ret) {
        char name[DOS_NAMELENGTH_ASCII], lname[LFN_NAMELENGTH+1];
        uint32_t size, hsize; uint16_t date; uint16_t time; uint8_t attr;
        DOS_DTA find_dta(dos.tables.tempdta);
        find_dta.GetResult(name, lname, size, hsize, date, time, attr);

        char source_basename[DOS_NAMELENGTH_ASCII];
        strcpy(source_basename, name); // Preserve the complete filename before DTAExtendName modifies it

        char match[DOS_FCBNAME];
        char file_name[9]; char ext[4];
        DTAExtendName(name, file_name, ext);
        memcpy(match, file_name, 8);
        memcpy(match + 8, ext, 3);
        match[11] = 0;


        char rename[11];
        memcpy(rename, newname + 2, 8); // Skip the drive prefix and copy the filename
        memcpy(rename + 8, newname + 11, 3); // Copy the extension without the separator

        /* Expand wildcards separately in the filename and extension. */
        for(unsigned int i = 0; i < 11; i++) {
            if(rename[i] == '*') {
                unsigned int end = (i < 8) ? 8 : 11;
                for(unsigned int j = i; j < end; j++)
                    rename[j] = match[j];
                i = end - 1;
            }
            else if(rename[i] == '?') {
                rename[i] = match[i];
            }
        }

        char rename_name[DOS_NAMELENGTH_ASCII];
        DOS_FCBNameJoin(rename, rename + 8, rename_name);

        char source_name[DOS_PATHLENGTH];
        char dest_name[DOS_PATHLENGTH];
        strcpy(source_name, oldname);
        strcpy(dest_name, newname);

        /* Replace the ? characters in the source and destination names */
        char* source_base = strrchr_dbcs(source_name, '\\');
        char* dest_base = strrchr_dbcs(dest_name, '\\');
        if(source_base) source_base++;
        else source_base = source_name + 2; // Keep the FCB drive prefix
        if(dest_base) dest_base++;
        else dest_base = dest_name + 2; // Keep the FCB drive prefix

        strcpy(source_base, source_basename);
        strcpy(dest_base, rename_name);

        if(!DOS_MakeName(source_name, fullname, &drive)) {
            dos.dta(old_dta); // Restore the caller's DTA
            return false;
        }

        DOS_PSP psp(dos.psp());
        for(uint8_t i = 0; i < DOS_FILES; i++) {
            if(Files[i] && Files[i]->IsOpen() && Files[i]->IsName(fullname)) {
                uint16_t handle = psp.FindEntryByHandle(i);
                //(more than once maybe)
                if(handle == 0xFFu) {
                    DOS_CloseFile(i, true);
                }
                else {
                    DOS_CloseFile(handle);
                }
            }
        }

        if(!DOS_Rename(source_name, dest_name)) {
            //LOG_MSG("FCB rename '%s' -> '%s' failed", source_name, dest_name);
            dos.dta(old_dta); // Restore the caller's DTA
            return false;
        }

        ret = DOS_FindNext();
    }

    dos.dta(old_dta); // Restore the caller's DTA
    return true;
}

void DOS_FCBSetRandomRecord(uint16_t seg, uint16_t offset) {
	DOS_FCB fcb(seg,offset);
	uint16_t block;uint8_t rec;
	fcb.GetRecord(block,rec);
	fcb.SetRandom(block*128u+rec);
}


bool DOS_FileExists(char const * const name) {
	char fullname[DOS_PATHLENGTH];uint8_t drive;
	if (!DOS_MakeName(name,fullname,&drive)) return false;
#if !defined(OSFREE)
# if defined(WIN32) && !(defined(__MINGW32__) && !defined(__MINGW64_VERSION_MAJOR))
	if (Network_IsNetworkResource(name)) return Network_FileExists(fullname);
# endif
#endif
	return Drives[drive]->FileExists(fullname);
}

bool DOS_GetAllocationInfo(uint8_t drive,uint16_t * _bytes_sector,uint8_t * _sectors_cluster,uint16_t * _total_clusters) {
	if (!drive) drive =  DOS_GetDefaultDrive();
	else drive--;
	if (drive >= DOS_DRIVES || !Drives[drive]) {
		DOS_SetError(DOSERR_INVALID_DRIVE);
		return false;
	}
	uint16_t _free_clusters;
	Drives[drive]->AllocationInfo(_bytes_sector,_sectors_cluster,_total_clusters,&_free_clusters);
	SegSet16(ds,RealSeg(dos.tables.mediaid));
	reg_bx=RealOff(dos.tables.mediaid+drive*dos.tables.dpb_size);
	return true;
}

bool DOS_SetDrive(uint8_t drive) {
	if (Drives[drive]) {
		DOS_SetDefaultDrive(drive);
		return true;
	} else {
		return false;
	}
}

bool DOS_GetFileDate(uint16_t entry, uint16_t* otime, uint16_t* odate) {
	uint32_t handle=RealHandle(entry);
	if (handle>=DOS_FILES) {
		DOS_SetError(DOSERR_INVALID_HANDLE);
		return false;
	}
#if !defined(OSFREE)
# if defined(WIN32) && !(defined(__MINGW32__) && !defined(__MINGW64_VERSION_MAJOR))
	if(Network_IsActiveResource(entry))
		return Network_GetFileDate(entry, otime, odate);
# endif
#endif
    if (!Files[handle] || !Files[handle]->IsOpen()) {
		DOS_SetError(DOSERR_INVALID_HANDLE);
		return false;
	}
	if (!Files[handle]->UpdateDateTimeFromHost()) {
		DOS_SetError(DOSERR_INVALID_HANDLE);
		return false; 
	}
	*otime = Files[handle]->time;
	*odate = Files[handle]->date;
	return true;
}

bool DOS_SetFileDate(uint16_t entry, uint16_t ntime, uint16_t ndate)
{
	uint32_t handle=RealHandle(entry);
	if (handle>=DOS_FILES) {
		DOS_SetError(DOSERR_INVALID_HANDLE);
		return false;
	}
#if !defined(OSFREE)
# if defined(WIN32) && !(defined(__MINGW32__) && !defined(__MINGW64_VERSION_MAJOR))
	if(Network_IsActiveResource(entry))
		return Network_SetFileDate(entry, ntime, ndate);
# endif
#endif
	if (!Files[handle]) {
		DOS_SetError(DOSERR_INVALID_HANDLE);
		return false;
	}
	Files[handle]->time = ntime;
	Files[handle]->date = ndate;
	Files[handle]->newtime = true;

	return true;
}

extern int swapInDisksSpecificDrive;
void DOS_SetupFiles (void) {
	/* Setup the File Handles */
	Files = new DOS_File * [DOS_FILES];
	uint32_t i;
	for (i=0;i<DOS_FILES;i++) {
		Files[i]=nullptr;
	}
	/* Setup the Virtual Disk System */
	for (i=0;i<DOS_DRIVES;i++) {
		if (Drives[i]) DriveManager::UnmountDrive(i);
		Drives[i]=nullptr;
	}
	for (int i=0; i<MAX_DISK_IMAGES; i++) {
		if (imageDiskList[i]) {
			delete imageDiskList[i];
			imageDiskList[i] = NULL;
		}
	}
	if (swapInDisksSpecificDrive != -1) {
		for (size_t si=0;si < MAX_SWAPPABLE_DISKS;si++) {
			if (diskSwap[si] != NULL) {
				diskSwap[si]->Release();
				diskSwap[si] = NULL;
			}
		}
		swapInDisksSpecificDrive = -1;
	}
	Drives[25]=new Virtual_Drive();
}

// save state support
void DOS_File::SaveState( std::ostream& stream )
{
	uint32_t file_namelen, seek_pos;


	file_namelen = (uint32_t)strlen( name );
	seek_pos = GetSeekPos();

	//******************************************
	//******************************************
	//******************************************

	// - pure data
	WRITE_POD( &file_namelen, file_namelen );
	WRITE_POD_SIZE( name, file_namelen );

	WRITE_POD( &flags, flags );
	WRITE_POD( &open, open );

	WRITE_POD( &attr, attr );
	WRITE_POD( &time, time );
	WRITE_POD( &date, date );
	WRITE_POD( &refCtr, refCtr );
	WRITE_POD( &hdrive, hdrive );

	//******************************************
	//******************************************
	//******************************************

	// - reloc ptr
	WRITE_POD( &seek_pos, seek_pos );
}


void DOS_File::LoadState( std::istream& stream, bool pop )
{
	uint32_t file_namelen, seek_pos;
	char *file_name;

	//******************************************
	//******************************************
	//******************************************

	// - pure data
	READ_POD( &file_namelen, file_namelen );
	file_name = (char*)alloca( file_namelen * sizeof(char) );
	READ_POD_SIZE( file_name, file_namelen );

	READ_POD( &flags, flags );
	READ_POD( &open, open );

	READ_POD( &attr, attr );
	READ_POD( &time, time );
	READ_POD( &date, date );
	READ_POD( &refCtr, refCtr );
	READ_POD( &hdrive, hdrive );

	//******************************************
	//******************************************
	//******************************************

	// - reloc ptr
	READ_POD( &seek_pos, seek_pos );

	if (pop)
		return;

	if( open ) Seek( &seek_pos, DOS_SEEK_SET );
	else Close();
}

extern bool dos_kernel_disabled;
extern uint8_t ZDRIVE_NUM;
struct Alloc {
    uint16_t bytes_sector;
    uint8_t sectors_cluster;
    uint16_t total_clusters;
    uint16_t free_clusters;
    uint8_t mediaid;
};
Alloc lalloc, oalloc;
struct Opts {
    uint32_t bytesector;
    uint32_t cylsector;
    uint32_t headscyl;
    uint32_t cylinders;
    int mounttype;
    uint8_t mediaid;
    unsigned char CDROM_drive;
    /* NOT `unsigned long`: that is 4 bytes on Windows (LLP64) and 8 on
     * Linux/macOS (LP64), and this struct is written verbatim by WRITE_POD,
     * so its size is part of the on-disk savestate format -- widening it
     * makes a saved state unreadable on the other platform. A CD sector
     * offset does not need more than 32 bits. */
    uint32_t cdrom_sector_offset;
    unsigned char floppy_emu_type;
};
Opts opts;
char overlaydir[CROSS_LEN];
void MSCDEX_SetCDInterface(int intNr, int forceCD);
/* Devices in the DOS file table. The save state has savestate_device_first plus the index here in place of the file data,
 * the order must not change. 0xff is an unused entry, 0xfe any of these devices in older save states. */
static const char * const savestate_devices[] = {
	"NUL", /* earth 2140 needs this */
	"CON",
	"LPT1",
	"PRN",
	"AUX",
	"EMMXXXX0", /* raiden needs this */
	"CLOCK$",
	"MVPROAS", /* the built-in Pro AudioSpectrum driver, pasdrv.cpp */
	"COM1", "COM2", "COM3", "COM4", "LPT2", "LPT3" /* no room for more: FEh and FFh have other meanings */
};
static const uint8_t savestate_device_count = (uint8_t)(sizeof(savestate_devices) / sizeof(savestate_devices[0]));
static const uint8_t savestate_device_first = 0xf0;

static DOS_File *OpenSaveStateDevice( const char *name ) {
	DOS_FindDevice( name ); /* a device driver of the guest is only in Devices[] after a program has opened it */
	for( unsigned int i=0; i<DOS_DEVICES; i++ ) {
		if( Devices[i] == NULL || !Devices[i]->IsName( name ) ) continue;
		if( Devices[i]->GetInformation() & DeviceInfoFlags::ExternalDevice )
			return new DOS_ExtDevice( *(DOS_ExtDevice*)Devices[i] );
		return new DOS_Device( *Devices[i] );
	}
	return NULL;
}

void POD_Save_DOS_Files( std::ostream& stream )
{
    char dinfo[256] = {0};
    WRITE_POD( &ZDRIVE_NUM, ZDRIVE_NUM);
	if (!dos_kernel_disabled) {
		// 1. Do drives first (directories -> files)
		// 2. Then files next

		for( int i=2; i<DOS_DRIVES+2; i++ ) {
            int lcv=i<DOS_DRIVES?i:i-DOS_DRIVES;
			uint8_t drive_valid;

			drive_valid = 0;
			if(!Drives[lcv]) drive_valid = 0xff;

			//**********************************************
			//**********************************************
			//**********************************************

			// - reloc ptr
			WRITE_POD( &drive_valid, drive_valid );
			if( drive_valid == 0xff ) continue;

            strcpy(dinfo, Drives[lcv]->GetInfo());
            WRITE_POD( &dinfo, dinfo);
            *overlaydir=0;
            if (!strncmp(dinfo,"local directory ",16) || !strncmp(dinfo,"CDRom ",6) || !strncmp(dinfo,"PhysFS directory ",17) || !strncmp(dinfo,"PhysFS CDRom ",13) ) {
                localDrive *ldp = dynamic_cast<localDrive*>(Drives[lcv]);
#if !defined(OSFREE)
                if (!ldp) ldp = dynamic_cast<cdromDrive*>(Drives[lcv]);
                if (!ldp) ldp = dynamic_cast<physfsDrive*>(Drives[lcv]);
#endif
                if (ldp) {
                    lalloc.bytes_sector=ldp->allocation.bytes_sector;
                    lalloc.sectors_cluster=ldp->allocation.sectors_cluster;
                    lalloc.total_clusters=ldp->allocation.total_clusters;
                    lalloc.free_clusters=ldp->allocation.free_clusters;
                    lalloc.mediaid=ldp->allocation.mediaid;
                }
                Overlay_Drive *odp = dynamic_cast<Overlay_Drive*>(Drives[lcv]);
                if (odp) {
                    strcpy(overlaydir,odp->getOverlaydir());
                    oalloc.bytes_sector=odp->allocation.bytes_sector;
                    oalloc.sectors_cluster=odp->allocation.sectors_cluster;
                    oalloc.total_clusters=odp->allocation.total_clusters;
                    oalloc.free_clusters=odp->allocation.free_clusters;
                    oalloc.mediaid=odp->allocation.mediaid;
                } else {
#if !defined(OSFREE)
                    physfsDrive *pdp = dynamic_cast<physfsDrive*>(Drives[lcv]);
                    if (pdp && pdp->getOverlaydir())
                        strcpy(overlaydir,pdp->getOverlaydir());
#endif
                }
            } else if (!strncmp(dinfo,"fatDrive ",9)) {
#if !defined(OSFREE)
                fatDrive *fdp = dynamic_cast<fatDrive*>(Drives[lcv]);
                if (fdp) {
                    opts.bytesector=fdp->loadedDisk?fdp->loadedDisk->sector_size:fdp->opts.bytesector;
                    opts.cylsector=fdp->loadedDisk?fdp->loadedDisk->sectors:fdp->opts.cylsector;
                    opts.headscyl=fdp->loadedDisk?fdp->loadedDisk->heads:fdp->opts.headscyl;
                    opts.cylinders=fdp->loadedDisk?fdp->loadedDisk->cylinders:fdp->opts.cylinders;
                    opts.mounttype=fdp->opts.mounttype;
                    opts.mediaid=fdp->GetMediaByte();
                    opts.CDROM_drive=fdp->el.CDROM_drive;
                    opts.cdrom_sector_offset=fdp->el.cdrom_sector_offset;
                    opts.floppy_emu_type=fdp->el.floppy_emu_type;
                }
#endif
            }

            WRITE_POD( &overlaydir, overlaydir);
            WRITE_POD( &lalloc, lalloc);
            WRITE_POD( &oalloc, oalloc);
            WRITE_POD( &opts, opts);
			Drives[lcv]->SaveState(stream);
		}

		for( unsigned int lcv=0; lcv<DOS_FILES; lcv++ ) {
			uint8_t file_valid;
			char *file_name;
			uint8_t file_namelen, file_drive, file_flags;

			file_valid = 0;
			if( !Files[lcv] || Files[lcv]->GetName() == NULL ) file_valid = 0xff;
			else {
				for( uint8_t i=0; i<savestate_device_count; i++ )
					if( strcmp( Files[lcv]->GetName(), savestate_devices[i] ) == 0 ) file_valid = (uint8_t)(savestate_device_first + i);
			}

			// - reloc ptr
			WRITE_POD( &file_valid, file_valid );
			// system files
			if( file_valid == 0xff ) continue;
			if( file_valid >= savestate_device_first ) {
				WRITE_POD( &Files[lcv]->refCtr, Files[lcv]->refCtr );
				continue;
			}

			//**********************************************
			//**********************************************
			//**********************************************

			file_namelen = (uint8_t)( strlen( Files[lcv]->name ) + 1 );
			file_name = (char *) alloca( file_namelen );
			strcpy( file_name, Files[lcv]->name );

			file_drive = Files[lcv]->GetDrive();
			file_flags = Files[lcv]->flags;

			// - Drives->FileOpen vars (repeat copy)
			WRITE_POD( &file_namelen, file_namelen );
			WRITE_POD_SIZE( file_name, file_namelen );

			WRITE_POD( &file_drive, file_drive );
			WRITE_POD( &file_flags, file_flags );

			Files[lcv]->SaveState(stream);
		}
	} else {
        for( int i=2; i<DOS_DRIVES+2; i++ ) {
            int lcv=i<DOS_DRIVES?i:i-DOS_DRIVES;
			uint8_t drive_valid;
			drive_valid = 0;
			if(!Drives[lcv]) drive_valid = 0xff;
			WRITE_POD( &drive_valid, drive_valid );
			if( drive_valid == 0xff ) continue;
            strcpy(dinfo, Drives[lcv]->GetInfo());
            WRITE_POD( &dinfo, dinfo);
        }
    }

    for (int i=2; i<MAX_DISK_IMAGES+2; i++) {
        int d=i<MAX_DISK_IMAGES?i:i-MAX_DISK_IMAGES;
        bool valid=imageDiskList[d]!=NULL;
        WRITE_POD( &valid, valid );
        if (!valid) continue;
        char diskname[256];
        imageDiskElToritoFloppy *image = dynamic_cast<imageDiskElToritoFloppy *>(imageDiskList[d]);
        strcpy(diskname, image!=NULL?"El Torito floppy drive":imageDiskList[d]->diskname.c_str());
        WRITE_POD( &diskname, diskname );
        if (image!=NULL) {
            opts.CDROM_drive=image->CDROM_drive;
            opts.cdrom_sector_offset=image->cdrom_sector_offset;
            opts.floppy_emu_type=image->floppy_type;
            opts.mounttype=1;
        } else {
            imageDiskMemory* idmem = dynamic_cast<imageDiskMemory *>(imageDiskList[d]);
            imageDiskVHD* idvhd = dynamic_cast<imageDiskVHD *>(imageDiskList[d]);
            if (idmem!=NULL)
                opts.mounttype=2;
            else if (idvhd!=NULL)
                opts.mounttype=3;
            else {
                opts.bytesector=imageDiskList[d]->sector_size;
                opts.cylsector=imageDiskList[d]->sectors;
                opts.headscyl=imageDiskList[d]->heads;
                opts.cylinders=imageDiskList[d]->cylinders;
                opts.mounttype=0;
            }
        }
        WRITE_POD( &opts, opts);
    }
}

void DOS_EnableDriveMenu(char drv);
void IDE_Auto(signed char &index,bool &slave);
bool AttachToBiosByLetter(imageDisk* image, const char drive);
bool AttachToBiosAndIdeByLetter(imageDisk* image, const char drive, const unsigned char ide_index, const bool ide_slave);
bool AttachToBiosAndIdeByIndex(imageDisk* image, const unsigned char bios_drive_index, const unsigned char ide_index, const bool ide_slave);
bool IDE_Hard_Disk_Place(unsigned char bios_disk_index,signed char &index,bool &slave);
#if !defined(OSFREE)
imageDiskMemory* CreateRamDrive(Bitu sizes[], const int reserved_cylinders, const bool forceFloppy, Program* obj);
#endif

void unmount(int lcv) {
    if (!Drives[lcv] || lcv>=DOS_DRIVES-1) return;
    const isoDrive* cdrom = dynamic_cast<isoDrive*>(Drives[lcv]);
    if (DriveManager::UnmountDrive(lcv) == 0) {
        if (cdrom) IDE_CDROM_Detach(lcv);
        Drives[lcv]=nullptr;
        DOS_EnableDriveMenu('A'+lcv);
        mem_writeb(Real2Phys(dos.tables.mediaid)+lcv*dos.tables.dpb_size,0);
    }
}

/* Two names of the same image file, for example one relative and one absolute */
static bool SameImageFile(const std::string &a, const std::string &b) {
    if (a.empty() || b.empty()) return false;
    if (!strcasecmp(a.c_str(), b.c_str())) return true;
#if defined(WIN32)
    char pa[_MAX_PATH], pb[_MAX_PATH];
    return _fullpath(pa, a.c_str(), sizeof(pa)) != NULL && _fullpath(pb, b.c_str(), sizeof(pb)) != NULL && !_stricmp(pa, pb);
#else
    struct stat sa, sb;
    return stat(a.c_str(), &sa) == 0 && stat(b.c_str(), &sb) == 0 && sa.st_dev == sb.st_dev && sa.st_ino == sb.st_ino;
#endif
}

#if !defined(OSFREE)
/* Open the image file of a BIOS disk as the save state describes it. The fatDrive constructor knows the image formats.
 * The disk is there and usable for INT 13h and IDE also if there is no FAT file system on it (Windows NT's NTFS, a
 * booter, an empty disk), so this does not ask for one. The caller releases the image. NULL if it cannot be opened. */
static imageDisk *OpenSavedImage(const char *diskname, int mounttype, uint32_t bytesector, uint32_t cylsector, uint32_t headscyl, uint32_t cylinders) {
    imageDisk *image = NULL;
    if (mounttype == 3) {
        if (imageDiskVHD::Open(diskname, false, &image) != imageDiskVHD::OPEN_SUCCESS) return NULL;
        image->Addref();
        return image;
    }
    std::vector<std::string> options;
    fatDrive *drive = new fatDrive(diskname, bytesector, cylsector, headscyl, cylinders, options);
    if (drive->loadedDisk != NULL && (drive->created_successfully ||
        (drive->loadedDisk->heads != 0 && drive->loadedDisk->sectors != 0 && drive->loadedDisk->cylinders != 0))) {
        image = drive->loadedDisk;
        image->Addref();
    }
    delete drive;
    return image;
}
#endif

/* The hard disk images are not in a save state, only their names. The entry "Disk_Images" of the state tells in what
 * condition they were, SaveState::load() checks that before it loads anything:
 *  - A checksum of the first sector (boot code, partition table and Windows' disk signature). With it,
 *    POD_Load_DOS_Files() knows whether a mounted disk is a copy of the disk of the state, or another one that the
 *    guest must not write to.
 *  - Whether the image was written to after saving: the guest has parts of the file system in its memory, which do not
 *    fit then, and damages it with its next writes. */
static uint64_t saved_boot_sector[MAX_DISK_IMAGES]; /* 0 = not known */

static uint64_t BootSectorSum(imageDisk *disk) {
    if (disk == NULL || !disk->hardDrive || disk->getSectSize() == 0 || disk->getSectSize() > 4096) return 0;
    uint8_t sector[4096];
    if (disk->Read_AbsoluteSector(0, sector) != Int13Status::NoError) return 0;
    uint64_t sum = 0xCBF29CE484222325ull; /* FNV-1a, 64 bits */
    for (uint32_t i=0; i < disk->getSectSize(); i++) sum = (sum ^ sector[i]) * 0x100000001B3ull;
    return sum != 0 ? sum : 1;
}

/* time of the last write to the file, false if there is no such file */
static bool ImageFileTime(const std::string &name, imageDisk *open_image, int64_t &sec, uint32_t &nsec) {
    nsec = 0;
    /* what the C library still has in its buffer would change the time later */
    if (open_image != NULL && open_image->diskimg != NULL) fflush(open_image->diskimg);
#if defined(WIN32)
    /* Windows may update the time only when the file is closed or flushed */
    if (open_image != NULL && open_image->diskimg != NULL) _commit(_fileno(open_image->diskimg));
    struct _stati64 st;
    if (_stati64(name.c_str(), &st) != 0) return false;
#else
    struct stat st;
    if (stat(name.c_str(), &st) != 0) return false;
# if defined(LINUX)
    nsec = (uint32_t)st.st_mtim.tv_nsec;
# endif
#endif
    sec = (int64_t)st.st_mtime;
    return true;
}

static const uint32_t disk_images_version = 1;

void DiskImages_Save(std::ostream &stream) {
    const uint32_t version = disk_images_version;
    const uint8_t guest = dos_kernel_disabled ? 1 : 0; /* an operating system was booted */
    WRITE_POD( &version, version );
    WRITE_POD( &guest, guest );
    for (int d=0; d < MAX_DISK_IMAGES; d++) {
        imageDisk *disk = imageDiskList[d];
        const uint64_t sum = BootSectorSum(disk);
        int64_t sec = 0;
        uint32_t nsec = 0;
        const uint8_t known = (d > 1 && disk != NULL && disk->hardDrive && disk->ffdd == NULL && !disk->diskname.empty() &&
            ImageFileTime(disk->diskname, disk, sec, nsec)) ? 1 : 0;
        WRITE_POD( &sum, sum );
        WRITE_POD( &known, known );
        if (!known) continue;
        const uint32_t len = (uint32_t)disk->diskname.size();
        WRITE_POD( &len, len );
        stream.write(disk->diskname.data(), (std::streamsize)len);
        WRITE_POD( &sec, sec );
        WRITE_POD( &nsec, nsec );
        WRITE_POD( &disk->instance, disk->instance );
        WRITE_POD( &disk->write_count, disk->write_count );
    }
}

/* nothing is known about the images of the state (it is older) */
void DiskImages_Forget(void) {
    for (int d=0; d < MAX_DISK_IMAGES; d++) saved_boot_sector[d] = 0;
}

/* Compare the images with those of the state. An empty string if all is well. */
std::string DiskImages_Check(std::istream &stream, bool &guest) {
    std::string problems;
    uint32_t version = 0;
    uint8_t g = 0;

    DiskImages_Forget();
    READ_POD( &version, version );
    READ_POD( &g, g );
    guest = g != 0;
    if (!stream.good() || version != disk_images_version) return problems;

    for (int d=0; d < MAX_DISK_IMAGES; d++) {
        uint64_t sum = 0, instance = 0, writes = 0;
        int64_t sec = 0, now_sec = 0;
        uint32_t nsec = 0, now_nsec = 0, len = 0;
        uint8_t known = 0;
        READ_POD( &sum, sum );
        READ_POD( &known, known );
        if (!stream.good()) break;
        saved_boot_sector[d] = sum;
        if (!known) continue;
        READ_POD( &len, len );
        if (!stream.good() || len > 65536) break;
        std::string name(len, 0);
        stream.read(&name[0], (std::streamsize)len);
        READ_POD( &sec, sec );
        READ_POD( &nsec, nsec );
        READ_POD( &instance, instance );
        READ_POD( &writes, writes );
        if (!stream.good()) break;

        /* the image that POD_Load_DOS_Files() is going to use */
        imageDisk *disk = imageDiskList[d];
        if (disk != NULL && !SameImageFile(disk->diskname, name)) {
            if (ImageFileTime(name, NULL, now_sec, now_nsec)) disk = NULL;
            else if (sum != 0 && sum == BootSectorSum(disk)) name = disk->diskname;
            else disk = NULL;
        }
        bool changed;
        if (disk != NULL && disk->instance == instance) changed = disk->write_count != writes;
        else if (!ImageFileTime(name, disk, now_sec, now_nsec)) {
            problems += "Disk " + std::to_string(d) + " is missing: " + name + "\n";
            continue;
        }
        else changed = now_sec != sec || now_nsec != nsec || (disk != NULL && disk->write_count != 0);
        if (changed) problems += "Disk " + std::to_string(d) + " was changed after saving: " + name + "\n";
    }
    return problems;
}

void POD_Load_DOS_Files( std::istream& stream )
{
    char dinfo[256];
    std::vector<int> clist;
    clist.clear();
    uint8_t ZDRIVE_CUR = ZDRIVE_NUM;
    READ_POD( &ZDRIVE_NUM, ZDRIVE_NUM);
	if (!dos_kernel_disabled) {
        if (ZDRIVE_CUR != ZDRIVE_NUM) {
            Drives[ZDRIVE_NUM] = Drives[ZDRIVE_CUR];
            Drives[ZDRIVE_CUR] = nullptr;
        }
		// 1. Do drives first (directories -> files)
		// 2. Then files next

		for( int i=2; i<DOS_DRIVES+2; i++ ) {
            int lcv=i<DOS_DRIVES?i:i-DOS_DRIVES;
			uint8_t drive_valid;

			// - reloc ptr
			READ_POD( &drive_valid, drive_valid );
			if( drive_valid == 0xff ) {
                if (Drives[lcv] && lcv<DOS_DRIVES-1) unmount(lcv);
                continue;
            }

            READ_POD( &dinfo, dinfo);
            READ_POD( &overlaydir, overlaydir);
            READ_POD( &lalloc, lalloc);
            READ_POD( &oalloc, oalloc);
            READ_POD( &opts, opts);
#if !defined(WIN32)
            /* The mount path is stored verbatim, so a state saved on Windows
             * carries '\' separators. The code below unmounts the current
             * drive and rebuilds it from this string, so without translation
             * the new drive's base directory is a name containing a literal
             * backslash. localDrive does not validate it, so nothing is
             * logged and the guest simply fails every file access.
             *
             * Bounded by sizeof: READ_POD fills these buffers straight from
             * the file and does not guarantee a terminator. */
            for (size_t q = 0; q < sizeof(dinfo) && dinfo[q]; q++)
                if (dinfo[q] == '\\') dinfo[q] = CROSS_FILESPLIT;
            for (size_t q = 0; q < sizeof(overlaydir) && overlaydir[q]; q++)
                if (overlaydir[q] == '\\') overlaydir[q] = CROSS_FILESPLIT;
#endif
            if( Drives[lcv] && strcasecmp(Drives[lcv]->info, dinfo) && (!strncmp(dinfo,"local directory ",16) || !strncmp(dinfo,"CDRom ",6) || !strncmp(dinfo,"PhysFS directory ",17) || !strncmp(dinfo,"PhysFS CDRom ",13) || (!strncmp(dinfo,"isoDrive ",9) || !strncmp(dinfo,"fatDrive ",9))))
                unmount(lcv);
            if( !Drives[lcv] ) {
                std::vector<std::string> options;
                if (!strncmp(dinfo,"local directory ",16)) {
                    Drives[lcv]=new localDrive(dinfo+16,lalloc.bytes_sector,lalloc.sectors_cluster,lalloc.total_clusters,lalloc.free_clusters,lalloc.mediaid,options);
                    if (Drives[lcv]) {
                        DOS_EnableDriveMenu('A'+lcv);
                        mem_writeb(Real2Phys(dos.tables.mediaid)+lcv*dos.tables.dpb_size,lalloc.mediaid);
#if !defined(OSFREE)
                        if (strlen(overlaydir)) {
                            uint8_t error = 0;
                            Drives[lcv]=new Overlay_Drive(dynamic_cast<localDrive*>(Drives[lcv])->getBasedir(),overlaydir,oalloc.bytes_sector,oalloc.sectors_cluster,oalloc.total_clusters,oalloc.free_clusters,oalloc.mediaid,error,options);
                        }
#endif
                    } else
                        LOG_MSG("Error: Cannot restore drive from directory %s\n", dinfo+16);
                } else if (!strncmp(dinfo,"CDRom ",6) || !strncmp(dinfo,"PhysFS CDRom ",13)) {
                    int num = -1;
                    int error = 0;
                    int id, major, minor;
                    DOSBox_CheckOS(id, major, minor);
                    if ((id==VER_PLATFORM_WIN32_NT) && (major>5))
                        MSCDEX_SetCDInterface(CDROM_USE_IOCTL_DX, num);
                    else
                        MSCDEX_SetCDInterface(CDROM_USE_IOCTL_DIO, num);
                    if (!strncmp(dinfo,"PhysFS CDRom ",13)) {
#if !defined(OSFREE)
                        std::string str=std::string(dinfo+13);
                        std::size_t found=str.find(", ");
                        if (found!=std::string::npos)
                            str=str.substr(0,found);
                        Drives[lcv] = new physfscdromDrive('A'+lcv,(":"+str+"\\").c_str(),lalloc.bytes_sector,lalloc.sectors_cluster,lalloc.total_clusters,0,lalloc.mediaid,error,options);
#else
                        LOG_MSG("Physfs CDROM not supported");
#endif
                    } else {
#if !defined(OSFREE)
                        Drives[lcv] = new cdromDrive('A'+lcv,dinfo+6,lalloc.bytes_sector,lalloc.sectors_cluster,lalloc.total_clusters,lalloc.free_clusters,lalloc.mediaid,error,options);
#endif
                    }
                    if (Drives[lcv]) {
                        DOS_EnableDriveMenu('A'+lcv);
                        mem_writeb(Real2Phys(dos.tables.mediaid)+lcv*dos.tables.dpb_size,lalloc.mediaid);
                    } else
                        LOG_MSG("Error: Cannot restore drive from directory %s\n", dinfo+6);
                } else if (!strncmp(dinfo,"PhysFS directory ",17)) {
#if !defined(OSFREE)
                    int error = 0;
                    std::string str=std::string(dinfo+17);
                    std::size_t found=str.find(", ");
                    if (found!=std::string::npos)
                        str=str.substr(0,found);
                    Drives[lcv]=new physfsDrive('A'+lcv,(":"+str+"\\").c_str(),lalloc.bytes_sector,lalloc.sectors_cluster,lalloc.total_clusters,lalloc.free_clusters,lalloc.mediaid,error,options);
                    if (Drives[lcv]) {
                        if (strlen(overlaydir)) dynamic_cast<physfsDrive*>(Drives[lcv])->setOverlaydir(overlaydir);
                        DOS_EnableDriveMenu('A'+lcv);
                        mem_writeb(Real2Phys(dos.tables.mediaid)+lcv*dos.tables.dpb_size,lalloc.mediaid);
                    } else
                        LOG_MSG("Error: Cannot restore drive from directory %s\n", dinfo+16);
#else
                    LOG_MSG("Physfs not supported");
#endif
                } else if (!strncmp(dinfo,"isoDrive ",9) && *(dinfo+9)) {
                    MSCDEX_SetCDInterface(CDROM_USE_SDL, -1);
                    uint8_t mediaid = 0xF8;
                    int error = -1;
                    isoDrive* newDrive = new isoDrive('A'+lcv, dinfo+9, mediaid, error, options);
                    if (!error) {
                        Drives[lcv] = newDrive;
                        DriveManager::AppendDisk(lcv, newDrive);
                        DriveManager::InitializeDrive(lcv);
                        DOS_EnableDriveMenu('A'+lcv);
                        mem_writeb(Real2Phys(dos.tables.mediaid) + lcv*dos.tables.dpb_size, mediaid);
                        clist.push_back(lcv);
                    }
                    else
                        LOG_MSG("Error: Cannot restore drive %c: from CD image %s\n", 'A'+lcv, dinfo+9);
                } else if (!strncmp(dinfo,"fatDrive ",9)) {
#if !defined(OSFREE)
                    fatDrive* newDrive = NULL;
                    Bitu sizes[4] = { 0,0,0,0 };
                    if (opts.mounttype==1) {
                        imageDisk * newImage = new imageDiskElToritoFloppy((unsigned char)opts.CDROM_drive, opts.cdrom_sector_offset, opts.floppy_emu_type);
                        if (newImage != NULL) {
                            newImage->Addref();
                            newDrive = new fatDrive(newImage, options);
                            newImage->Release();
                        } else
                            LOG_MSG("Error: Cannot restore drive from El Torito floppy image.\n");

                    } else if (opts.mounttype==2) {
                        imageDiskMemory* image = CreateRamDrive(sizes, 0, lcv < 2 && sizes[0] == 0, NULL);
                        if (image != NULL && image->Format() == 0x00) {
                            image->Addref();
                            newDrive = new fatDrive(image, options);
                            image->Release();
                        }
                    } else if (opts.mounttype==3 && *(dinfo+9)) {
                        imageDisk* vhdImage = NULL;
                        if (imageDiskVHD::Open(dinfo+9, false, &vhdImage)==imageDiskVHD::OPEN_SUCCESS)
                            newDrive = new fatDrive(vhdImage, options);
                        vhdImage = NULL;
                    } else if (!opts.mounttype && *(dinfo+9))
                        newDrive = new fatDrive(dinfo+9, opts.bytesector, opts.cylsector, opts.headscyl, opts.cylinders, options);
                    if (newDrive && newDrive->created_successfully) {
                        Drives[lcv] = newDrive;
                        DriveManager::AppendDisk(lcv, newDrive);
                        DriveManager::InitializeDrive(lcv);
                        DOS_EnableDriveMenu('A'+lcv);
                        mem_writeb(Real2Phys(dos.tables.mediaid) + lcv*dos.tables.dpb_size, opts.mediaid);
                    } else if ((!opts.mounttype || opts.mounttype==3) && *(dinfo+9))
                        LOG_MSG("Error: Cannot restore drive %c: from image file %s\n", 'A'+lcv, dinfo+9);
#endif
                }
            }
			if( Drives[lcv] ) Drives[lcv]->LoadState(stream);
			else DOS_Drive::SkipState(stream); /* its image is gone */
		}

		//Alien Carnage - game creates and unlinks temp files
		//Here are two situations
		//1. Game already unlinked temp file, but information about file is still in Files[] and we saved it. In this case we must only pop old data from stream by loading. This is fixed.
		//2. Game still did not unlink file, We saved this information. Then was game restarted and temp files were removed. Then we try load save state, but we don't have temp file. This is not fixed
		DOS_File *dummy = NULL;

		for( unsigned int lcv=0; lcv<DOS_FILES; lcv++ ) {
			uint8_t file_valid;
			char *file_name;
			uint8_t file_namelen, file_drive, file_flags;

			// - reloc ptr
			READ_POD( &file_valid, file_valid );
			// ignore system files
			if( file_valid == 0xfe || (file_valid >= savestate_device_first && file_valid < savestate_device_first + savestate_device_count) ) {
				Bits refCtr = 0;
				READ_POD( &refCtr, refCtr );

				/* The program that had the device open may not be running here (Windows 3.1 loaded from
				 * a DOS prompt): open it. 0xfe is from older save states, which do not tell which device it was. */
				const char *devname = (file_valid == 0xfe) ? NULL : savestate_devices[file_valid - savestate_device_first];
				if( devname != NULL && !(Files[lcv] && Files[lcv]->GetName() != NULL && strcmp( Files[lcv]->GetName(), devname ) == 0) )
					Files[lcv] = OpenSaveStateDevice( devname );

				if( Files[lcv] ) Files[lcv]->refCtr = refCtr;
				else LOG_MSG("WARNING: Save-state restore could not open device %s for file handle %u",
					devname != NULL ? devname : "(unknown, older save state)",(unsigned int)lcv);
				continue;
			}

			// Detach any live pre-restore file object from this slot before loading
			// the saved entry. Closing/deleting the current object here can crash
			// during same-session restore for active protected-mode titles.
			// That goes for devices too (EMMXXXX0 of a running Windows 3.1): stopping here would
			// leave the rest of the table as it is and read what follows from the wrong place.
			if( Files[lcv] && Files[lcv]->GetName() != NULL )
				Files[lcv]=nullptr;

			// ignore NULL file
			if( file_valid == 0xff ) continue;

			//**********************************************
			//**********************************************
			//**********************************************

			// - Drives->FileOpen vars (repeat copy)

			READ_POD( &file_namelen, file_namelen );
			file_name = (char *) alloca( file_namelen );
			READ_POD_SIZE( file_name, file_namelen );

			READ_POD( &file_drive, file_drive );
			READ_POD( &file_flags, file_flags );


			// NOTE: Must open regardless to get 'new' DOS_File class
			if (file_drive >= DOS_DRIVES || Drives[file_drive] == nullptr) {
				LOG_MSG("WARNING: Save-state restore skipped file handle %u for drive %u ('%s'): drive entry missing during DOS file restore",
					(unsigned int)lcv,
					(unsigned int)file_drive,
					file_name);
				Files[lcv] = nullptr;
			}
			else {
				Drives[file_drive]->FileOpen( &Files[lcv], file_name, file_flags );
			}

			if( Files[lcv] ) {
				Files[lcv]->LoadState(stream, false);
			} else {
				//Alien carnage ->pop data for invalid file from stream
				if (dummy == NULL) {
					dummy = new LocalFile();
				}
				dummy->LoadState(stream, true);
			};
		}

		if (dummy != NULL) {
			delete dummy;
		}
	} else {
        for( int i=2; i<DOS_DRIVES+2; i++ ) {
            int lcv=i<DOS_DRIVES?i:i-DOS_DRIVES;
			uint8_t drive_valid;

			READ_POD( &drive_valid, drive_valid );
			if( drive_valid == 0xff ) {
                if (Drives[lcv]) unmount(lcv);
                continue;
            }
            READ_POD( &dinfo, dinfo);
            if( Drives[lcv] && strcasecmp(Drives[lcv]->info, dinfo))
                unmount(lcv);
            if (!Drives[lcv] && !strncmp(dinfo,"isoDrive ",9)) {
                std::vector<std::string> options;
                MSCDEX_SetCDInterface(CDROM_USE_SDL, -1);
                uint8_t mediaid = 0xF8;
                int error = -1;
                isoDrive* newDrive = new isoDrive('A'+lcv, dinfo+9, mediaid, error, options);
                if (!error) {
                    Drives[lcv] = newDrive;
                    DriveManager::AppendDisk(lcv, newDrive);
                    DriveManager::InitializeDrive(lcv);
                    mem_writeb(Real2Phys(dos.tables.mediaid) + lcv*dos.tables.dpb_size, mediaid);
                    clist.push_back(lcv);
                }
                else
                    LOG_MSG("Error: Cannot restore drive %c: from CD image %s\n", 'A'+lcv, dinfo+9);
            }
        }
    }

    for (int i=2; i<MAX_DISK_IMAGES+2; i++) {
        int d=i<MAX_DISK_IMAGES?i:i-MAX_DISK_IMAGES;
        bool ide_slave = false;
        signed char ide_index = -1;
        bool valid=false;
        READ_POD( &valid, valid );
        if (!valid) {
            if (imageDiskList[d]) {
                if (d > 1) IDE_Hard_Disk_Detach(d);
                imageDiskList[d]->Release();
                imageDiskList[d] = NULL;
                imageDiskChange[d] = true;
            }
            if (i==MAX_DISK_IMAGES-1)
                for (auto &it : clist) {
                    ide_slave = false;
                    ide_index = -1;
                    IDE_Auto(ide_index,ide_slave);
                    if (ide_index >= 0) IDE_CDROM_Attach(ide_index, ide_slave, it);
                }
            continue;
        }
        char diskname[256];
        READ_POD( &diskname, diskname );
        READ_POD( &opts, opts);
        Bitu sizes[4] = { 0,0,0,0 };
        ide_slave = false;
        ide_index = -1;
        const bool is_file = (!opts.mounttype || opts.mounttype==3) && *diskname;
        imageDisk *image_file = NULL;
        if( imageDiskList[d] && ((opts.mounttype==1 && dynamic_cast<imageDiskElToritoFloppy *>(imageDiskList[d])==NULL) || (opts.mounttype!=1 && !SameImageFile(imageDiskList[d]->diskname, diskname)))) {
            /* another image is mounted: open the one of the save state first, so that there is still a disk if it is gone */
            bool keep = false;
#if !defined(OSFREE)
            if (is_file) {
                image_file = OpenSavedImage(diskname, opts.mounttype, opts.bytesector, opts.cylsector, opts.headscyl, opts.cylinders);
                keep = image_file == NULL && saved_boot_sector[d] != 0 && saved_boot_sector[d] == BootSectorSum(imageDiskList[d]);
            }
#endif
            if (keep)
                LOG_MSG("Save state: the image file %s of BIOS disk %d cannot be opened. The mounted image %s has the same boot sector and is used instead. It must be as it was when the state was saved",
                    diskname, d, imageDiskList[d]->diskname.c_str());
            else {
                /* the new disk goes where the old one was */
                if (d > 1) {
                    if (!IDE_Hard_Disk_Place(d, ide_index, ide_slave)) ide_index = -1;
                    IDE_Hard_Disk_Detach(d);
                }
                if (image_file != NULL)
                    LOG_MSG("Save state: BIOS disk %d is the image file %s again, instead of %s", d, diskname, imageDiskList[d]->diskname.c_str());
                imageDiskList[d]->Release();
                imageDiskList[d] = NULL;
                imageDiskChange[d] = true;
            }
        }
        if (ide_index < 0) {
            ide_slave = false;
            IDE_Auto(ide_index,ide_slave);
        }
        if (imageDiskList[d])
            ;
        else if (opts.mounttype==1) {
            imageDisk * image = new imageDiskElToritoFloppy((unsigned char)opts.CDROM_drive, opts.cdrom_sector_offset, opts.floppy_emu_type);
            if (image) AttachToBiosByLetter(image, 'A'+d);
            else LOG_MSG("Warning: Cannot restore drive number from El Torito floppy image.\n");
        } else if (opts.mounttype==2) {
#if !defined(OSFREE)
            imageDiskMemory* image = CreateRamDrive(sizes, 0, d < 2 && sizes[0] == 0, NULL);
            if (image != NULL && image->Format() == 0x00) AttachToBiosAndIdeByLetter(image, d, (unsigned char)ide_index, ide_slave);
#endif
        } else if (is_file) {
#if !defined(OSFREE)
            if (image_file == NULL) image_file = OpenSavedImage(diskname, opts.mounttype, opts.bytesector, opts.cylsector, opts.headscyl, opts.cylinders);
            if (image_file == NULL)
                LOG_MSG("Save state: cannot open the image file %s of BIOS disk %d, the guest has no such disk now", diskname, d);
            else if (d > 1 && image_file->hardDrive)
                AttachToBiosAndIdeByIndex(image_file, (unsigned char)d, (unsigned char)ide_index, ide_slave);
            else
                AttachToBiosAndIdeByLetter(image_file, 'A'+d, (unsigned char)ide_index, ide_slave);
#endif
        }
        if (image_file != NULL) image_file->Release();
        if (i==MAX_DISK_IMAGES-1)
            for (auto &it : clist) {
                ide_slave = false;
                ide_index = -1;
                IDE_Auto(ide_index,ide_slave);
                if (ide_index >= 0) IDE_CDROM_Attach(ide_index, ide_slave, it);
            }
    }
}
