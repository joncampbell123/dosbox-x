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


#include "drives.h"
#include "dos_inc.h"
#include "logging.h"
#include "support.h"
#include "cross.h"

// STL stuff
#include <vector>
#include <iterator>
#include <algorithm>
#include <string>
#include <unordered_map>
#include <unordered_set>

#if defined (WIN32)   /* Win 32 */
#define WIN32_LEAN_AND_MEAN        // Exclude rarely-used stuff from
#include <windows.h>
#endif

#if defined (OS2)
#define INCL_DOSERRORS
#define INCL_DOSFILEMGR
#include <os2.h>
#endif

extern bool gbk;
char * DBCS_upcase(char * str);
bool isDBCSCP(), shiftjis_lead_byte(int c), isKanji1_gbk(uint8_t chr), filename_not_8x3(const char *n), filename_not_strict_8x3(const char *n);

bool SortByName(DOS_Drive_Cache::CFileInfo* const &a, DOS_Drive_Cache::CFileInfo* const &b) {
    return strcmp(a->shortname,b->shortname)<0;
}

bool SortByNameRev(DOS_Drive_Cache::CFileInfo* const &a, DOS_Drive_Cache::CFileInfo* const &b) {
    return strcmp(a->shortname,b->shortname)>0;
}

bool SortByDirName(DOS_Drive_Cache::CFileInfo* const &a, DOS_Drive_Cache::CFileInfo* const &b) {
    // Directories first...
    if (a->isDir!=b->isDir) return (a->isDir>b->isDir);
    return strcmp(a->shortname,b->shortname)<0;
}

bool SortByDirNameRev(DOS_Drive_Cache::CFileInfo* const &a, DOS_Drive_Cache::CFileInfo* const &b) {
    // Directories first...
    if (a->isDir!=b->isDir) return (a->isDir>b->isDir);
    return strcmp(a->shortname,b->shortname)>0;
}

// What a read of one directory knows of the entries it has made so far. During the read the
// entries are in the host's order, so a question about the earlier ones was a pass over all of
// them for each new entry; here it is one lookup.
struct DOS_Drive_Cache::ReadIndex {
    // It is the cache's readIndex for as long as it lives.
    ReadIndex(CFileInfo* read, ReadIndex*& slot) : dir(read), current(slot) { current = this; }
    ~ReadIndex() { current = nullptr; }
    CFileInfo* const dir;

    // The entries that need a generated alias, in the host's order. Their aliases are made once
    // every name that is an entry's own is known, so that no alias takes one of those names.
    std::vector<CFileInfo*> pending;

    bool Taken(const char* shortname) const { return shortNames.count(shortname)!=0; }
    // shortname is the entry's own, final, and stays where it is while the read lasts.
    void Take(const char* shortname) { shortNames.insert(shortname); }

    // The number to try next for an alias whose first try, first, was taken at nr. A family whose
    // count CreateShortNameID has lost starts from one number again and again: the read goes on
    // from where the last search from that name ended, every number before it being taken.
    Bitu NextTry(const std::string& first, Bitu nr) const {
        const auto found = resume.find(first);
        return found==resume.end() ? nr+1 : found->second;
    }
    void Remember(const std::string& first, Bitu next) { resume[first] = next; }

    // CreateAlias has put an alias in dir->longNameList.
    void AliasAdded(const char* alias) {
        if (lengthsMade) CountLength(alias);
    }

    // In CreateShortNameID's walk, the alias at nr of dir->longNameList compares equal to name.
    // CompareShortname compares name with an alias "PREFIX~N.EXT" over PREFIX alone unless name
    // is longer than PREFIX~N, so where every alias of the prefix has a "~N" of one length, each
    // compares as this one does, and the walk would step through all of them: the last one is
    // found by halves instead. Elsewhere nr stays where it is and the walk steps on.
    size_t LastOfPrefix(const char* name, size_t nr) {
        const std::vector<CFileInfo*>& list = dir->longNameList;
        if (!lengthsMade) {
            for (size_t i=0; i<list.size(); i++) CountLength(list[i]->shortname);
            lengthsMade = true;
        }
        const char* alias = list[nr]->shortname;
        const size_t prefix = strcspn(alias,"~"), number = strcspn(alias+prefix,".");
        if (alias[prefix]!='~') return nr;
        size_t namelen = strcspn(name,".");
        if (namelen>8) namelen = 8;
        if (namelen>prefix+number) return nr;
        const auto found = lengths.find(std::string(alias,prefix+1));
        if (found==lengths.end() || (found->second & (found->second-1))!=0) return nr;
        size_t low = nr, high = list.size()-1;
        while (low<high) {
            const size_t mid = (low+high+1)/2;
            if (!strncmp(list[mid]->shortname,alias,prefix+1)) low = mid; else high = mid-1;
        }
        return low;
    }

private:
    // a bit per length of "~N" among the aliases of a "PREFIX~"
    void CountLength(const char* alias) {
        const size_t prefix = strcspn(alias,"~");
        if (alias[prefix]=='~') lengths[std::string(alias,prefix+1)] |= 1u << strcspn(alias+prefix,".");
    }

    ReadIndex*& current;

    struct NameHash {
        size_t operator()(const char* s) const {
            size_t h = 2166136261u;
            for (; *s; s++) h = (h ^ (unsigned char)*s) * 16777619u;
            return h;
        }
    };
    struct NameEqual {
        bool operator()(const char* a, const char* b) const { return !strcmp(a,b); }
    };
    std::unordered_set<const char*, NameHash, NameEqual> shortNames; // keys point into the entries
    std::unordered_map<std::string, Bitu> resume;
    std::unordered_map<std::string, unsigned> lengths;
    bool lengthsMade = false;
};

DOS_Drive_Cache::ReadIndex* DOS_Drive_Cache::ReadIndexOf(CFileInfo* dir) {
    return (readIndex && readIndex->dir==dir) ? readIndex : nullptr;
}

bool DOS_ShortNameWithSpace(const char* name) {
    if (!strchr(name,' ') || name[0]==' ' || name[0]=='.') return false;
    const char* dot = strchr(name,'.');
    const size_t len = dot ? (size_t)(dot-name) : strlen(name);
    if (name[len-1]==' ') return false;
    if (dot && (dot[1]==0 || dot[strlen(dot)-1]==' ')) return false;
    char probe[CROSS_LEN];
    safe_strncpy(probe,name,CROSS_LEN);
    for (char* p=probe; *p; p++) if (*p==' ') *p='_';
    return !filename_not_8x3(probe);
}

static void UpperName(const char* name, char* upper) {
    safe_strncpy(upper,name,CROSS_LEN);
    if (IS_PC98_ARCH || isDBCSCP()) DBCS_upcase(upper);
    else upcase(upper);
}

/* The names with a space ReadDir has given in the directory it is reading. During the read that
 * directory's list is not sorted, so FindSpaced cannot tell whether such a name is taken, and on
 * a host that tells case apart two names can upper-case to one. A name with a space never equals
 * a generated alias or a name without one, so these are the only names it can meet. */
static DOS_Drive_Cache::CFileInfo* spaced_dir = NULL;
static std::unordered_set<std::string> spaced_names;

/* A directory's names with a space, each to the short name (the alias) of the entry that holds it.
 * Made from fileList the first time it is asked and kept as entries are made; an entry that has
 * left fileList is found missing when its name is next asked. */
struct DOS_Drive_Cache::SpacedNames : std::unordered_map<std::string, std::string> {};

DOS_Drive_Cache::CFileInfo::~CFileInfo(void) {
    for (uint32_t i=0; i<fileList.size(); i++) delete fileList[i];
    fileList.clear();
    longNameList.clear();
    delete spacedNames;
}

// Where in curDir->fileList the entry is that holds name (upper case) as its name with a space; -1
// if none does. Outside a read only: fileList is in strcmp order of the short names.
Bits DOS_Drive_Cache::FindSpaced(CFileInfo* curDir, const char* name) {
    char upper[CROSS_LEN];
    if (!curDir->spacedNames) {
        curDir->spacedNames = new SpacedNames;
        for (CFileInfo* info : curDir->fileList)
            if (info->spaced) {
                UpperName(info->orgname,upper);
                (*curDir->spacedNames)[upper] = info->shortname;
            }
    }
    const auto found = curDir->spacedNames->find(name);
    if (found == curDir->spacedNames->end()) return -1;
    const std::vector<CFileInfo*>& list = curDir->fileList;
    auto it = std::lower_bound(list.begin(), list.end(), found->second.c_str(),
        [](CFileInfo* const &a, const char* b) { return strcmp(a->shortname,b)<0; });
    for (; it!=list.end() && !strcmp((*it)->shortname,found->second.c_str()); ++it) {
        if (!(*it)->spaced) continue;
        UpperName((*it)->orgname,upper);
        if (!strcmp(upper,name)) return (Bits)(it-list.begin());
    }
    curDir->spacedNames->erase(found);
    return -1;
}

DOS_Drive_Cache::DOS_Drive_Cache(void) {
    dirBase         = new CFileInfo;
    save_dir        = nullptr;
    srchNr          = 0;
    label[0]        = 0;
    basePath[0]     = 0;
    nextFreeFindFirst   = 0;
    for (uint32_t i=0; i<MAX_OPENDIRS; i++) { dirSearch[i] = nullptr; dirFindFirst[i] = nullptr; }
    SetDirSort(DIRALPHABETICAL);
    updatelabel = true;
}

DOS_Drive_Cache::DOS_Drive_Cache(const char* path, DOS_Drive *drive) {
    dirBase         = new CFileInfo;
    save_dir        = nullptr;
    srchNr          = 0;
    label[0]        = 0;
    basePath[0]     = 0;
    nextFreeFindFirst   = 0;
    for (uint32_t i=0; i<MAX_OPENDIRS; i++) { dirSearch[i] = nullptr; dirFindFirst[i] = nullptr; }
    SetDirSort(DIRALPHABETICAL);
    SetBaseDir(path,drive);
    updatelabel = true;
}

DOS_Drive_Cache::~DOS_Drive_Cache(void) {
    Clear();
    for (uint32_t i=0; i<MAX_OPENDIRS; i++) { DeleteFileInfo(dirFindFirst[i]); dirFindFirst[i]=nullptr; }
}

void DOS_Drive_Cache::Clear(void) {
    DeleteFileInfo(dirBase); dirBase = nullptr;
    nextFreeFindFirst   = 0;
    for (uint32_t i=0; i<MAX_OPENDIRS; i++) dirSearch[i] = nullptr;
}

void DOS_Drive_Cache::EmptyCache(void) {
    // Empty Cache and reinit
    Clear();
    dirBase     = new CFileInfo;
    save_dir    = nullptr;
    srchNr      = 0;
    if (basePath[0] != 0) SetBaseDir(basePath,drive);
}

void DOS_Drive_Cache::SetLabel(const char* vname,bool cdrom,bool allowupdate) {
/* allowupdate defaults to true. if mount sets a label then allowupdate is
 * false and will this function return at once after the first call.
 * The label will be set at the first call. */

    if(!this->updatelabel) return;
    this->updatelabel = allowupdate;
    Set_Label(vname,label,cdrom);
    LOG(LOG_DOSMISC,LOG_NORMAL)("DIRCACHE: Set volume label to %s",label);
}

uint16_t DOS_Drive_Cache::GetFreeID(CFileInfo* dir) {
    if (dir->id != MAX_OPENDIRS)
        return dir->id;
    for (uint16_t i=0; i<MAX_OPENDIRS; i++) {
        if (!dirSearch[i]) {
            dir->id = i;
            return i;
        }
    }
    LOG(LOG_FILES,LOG_NORMAL)("DIRCACHE: Too many open directories!");
    dir->id = 0;
    return 0;
}

void DOS_Drive_Cache::SetBaseDir(const char* baseDir, DOS_Drive *drive) {
    if (strlen(baseDir) == 0) return;

    uint16_t id;
    if (basePath != baseDir) strcpy(basePath,baseDir); /* NTS: pointer check because Valgrind says this was called with basePath == baseDir */
    this->drive = drive;
    if (OpenDir(baseDir,id)) {
        char* result = nullptr, *lresult = nullptr;
        ReadDir(id,result,lresult);
    }
    // Get Volume Label
#if defined (WIN32) || defined (OS2)
    char labellocal[256]={ 0 };
    char drives[4] = "C:\\";
    drives[0] = basePath[0];
#if defined (WIN32)
    if (GetVolumeInformation(drives,labellocal,256,NULL,NULL,NULL,NULL,0)) {
    bool cdrom = false;
    UINT test = GetDriveType(drives);
    if(test == DRIVE_CDROM) cdrom = true;
#else // OS2
    //TODO determine whether cdrom or not!
    FSINFO fsinfo;
    ULONG drivenumber = drives[0];
    if (drivenumber > 26) { // drive letter was lowercase
        drivenumber = drives[0] - 'a' + 1;
    }
    APIRET rc = DosQueryFSInfo(drivenumber, FSIL_VOLSER, &fsinfo, sizeof(FSINFO));
    if (rc == NO_ERROR) {
        bool cdrom = false;
#endif
        /* Set label and allow being updated */
        SetLabel(labellocal,cdrom,true);
    }
#endif
}

bool DOS_Drive_Cache::ExpandName(char* path) {
    const char* expanded = GetExpandName(path);
    if (!expanded) return false;
    strcpy(path,expanded);
    return true;
}

// NULL when the expanded path would not fit in CROSS_LEN, or when path is NULL (GetCrossedName's answer)
char* DOS_Drive_Cache::GetExpandName(const char* path) {
    static char work [CROSS_LEN] = { 0 };
    char dir [CROSS_LEN];

    if (!path) return nullptr;
    work[0] = 0;
    strcpy (dir,path);

    const char* pos = strrchr_dbcs((char *)path,CROSS_FILESPLIT);

    if (pos) dir[pos-path+1] = 0;
    CFileInfo* dirInfo = FindDirInfo(dir, work);
    if (!dirInfo) return nullptr;

    if (pos) {
        // Last Entry = File
        strcpy(dir,pos+1);
        GetLongName(dirInfo, dir);
        if (strlen(work)+strlen(dir)>=CROSS_LEN) return nullptr;
        strcat(work,dir);
    }

    if (*work) {
        size_t len = strlen(work);
#if defined (WIN32)
//What about OS/2
		if(check_last_split_char(work, len, CROSS_FILESPLIT) && (len >= 2) && (work[len-2] != ':')) {
#else
		if((len > 1) && check_last_split_char(work, len, CROSS_FILESPLIT)) {
#endif
            work[len-1] = 0; // Remove trailing slashes except when in root
        }
    }
    return work;
}

bool DOS_Drive_Cache::AddEntry(const char* path, bool checkExists, bool isDir) {
    // Get Last part...
    char expand [CROSS_LEN];

    const char* pos = strrchr_dbcs((char *)path,CROSS_FILESPLIT);

    if (pos) {
        // Only the folder is looked up: a lookup of the whole path walks into the entry this adds,
        // and the cache still holds it after the host deleted it, so the entry lands inside itself.
        char dirpath[CROSS_LEN], file[CROSS_LEN];
        strcpy(dirpath,path);
        dirpath[pos-path+1] = 0;
        CFileInfo* dir = FindDirInfo(dirpath,expand);
        {FILE*f=fopen("/tmp/dosbox-probe.txt","a"); if(f){fprintf(f,"AddEntry %s dirfound=%d\n",path,(int)(dir!=nullptr)); fclose(f);}}
        if (!dir) return false;

        strcpy(file,pos+1);
        // Check if file already exists, then don't add new entry...
        if (checkExists) {
            if (GetLongName(dir,file)>=0) {FILE*f=fopen("/tmp/dosbox-probe.txt","a"); if(f){fprintf(f,"AddEntry exists %s\n",file); fclose(f);} return false; }
        }

        char sfile[DOS_NAMELENGTH];
        sfile[0]=0;
        CreateEntry(dir,file,sfile,isDir);

        Bits index = GetLongName(dir,file);
        if (index>=0) {
            // Check if there are any open search dir that are affected by this...
            if (dir) for (uint32_t i=0; i<MAX_OPENDIRS; i++) {
                if ((dirSearch[i]==dir) && ((uint32_t)index<=dirSearch[i]->nextEntry))
                    dirSearch[i]->nextEntry++;
            }
        }
        //      LOG_DEBUG("DIR: Added Entry %s",path);
        return true;
    } else {
//      LOG_DEBUG("DIR: Error: Failed to add %s",path);
    }
    return false;
}

void DOS_Drive_Cache::AddEntryDirOverlay(const char* path, char *sfile, bool checkExists) {
  // Get Last part...
  char file   [CROSS_LEN];
  char expand [CROSS_LEN];
  char dironly[CROSS_LEN + 1];

  //When adding a directory, the directory we want to operate inside in is the above it. (which can go wrong if the directory already exists.)
  strcpy(dironly,path);
  char* post = strrchr_dbcs(dironly,CROSS_FILESPLIT);

  if (post) {
#if defined (WIN32)
      //OS2 ?
      if (post > dironly && *(post - 1) == ':' && (post - dironly) == 2)
          post++; //move away from X: as need to end up with "x:\"
#else
  //Lets hope this is not really used.. (root folder specified as overlay)
      if (post == dironly)
          post++; //move away from /
#endif
      *post = 0; //TODO take care of AddEntryDIR D:\\piet) (so mount d d:\ as base)
      *(post + 1) = 0; //As FindDirInfo is skipping over the base directory
  }
  CFileInfo* dir = FindDirInfo(dironly,expand);
  if (!dir) return;
  const char* pos = strrchr_dbcs((char *)path,CROSS_FILESPLIT);

  char sname[CROSS_LEN], *p=strrchr_dbcs(sfile, '\\');
  if (p!=NULL)
	strcpy(sname, p+1);
  else
	strcpy(sname, sfile);
  if (pos) {
      strcpy(file,pos + 1);
      // Check if directory already exists, then don't add new entry...
      if (checkExists) {
          Bits index = GetLongName(dir,(char *)(!strlen(sname)||filename_not_strict_8x3(sname)?file:sname));
          if (index >= 0) {
              //directory already exists, but most likely empty.
              dir = dir->fileList[index];
              if (dir->isOverlayDir && dir->fileList.empty()) {
                  //maybe care about searches ? but this function should only run on cache inits/refreshes.
                  //add dot entries
                  CreateEntry(dir,".",".",true);
                  CreateEntry(dir,"..","..",true);
              }
              return;
          }
      }

      if (filename_not_strict_8x3(sname)) sname[0]=0;
      char* genname=CreateEntry(dir,file,sname,true);
      Bits index = GetLongName(dir,(char *)(!strlen(sname)||filename_not_strict_8x3(sname)?file:sname));
	  if (strlen(genname)) {
		  strcpy(sfile, sname);
		  p=strrchr_dbcs(sfile, '\\');
		  if (p!=NULL) {
			  *(p+1)=0;
			  strcat(sfile, genname);
		  } else
			  strcpy(sfile, genname);
	  }
      if (index>=0) {
          uint32_t i;
          // Check if there are any open search dir that are affected by this...
          if (dir) for (i=0; i<MAX_OPENDIRS; i++) {
              if ((dirSearch[i]==dir) && ((uint32_t)index<=dirSearch[i]->nextEntry))
                  dirSearch[i]->nextEntry++;
          }

          dir = dir->fileList[index];
          dir->isOverlayDir = true;
          CreateEntry(dir,".",".",true);
          CreateEntry(dir,"..","..",true);
      }
      //      LOG_DEBUG("DIR: Added Entry %s",path);
  } else {
      //      LOG_DEBUG("DIR: Error: Failed to add %s",path);
    }
}

// FindDirInfo stops at the deepest folder it holds, which is another folder when the path names
// one the cache has not seen (made on the host since it was read).
bool DOS_Drive_Cache::HoldsFolderOf(const char* path) {
    const char* pos = strrchr_dbcs((char *)path,CROSS_FILESPLIT);
    if (!pos || (size_t)(pos-path+1)<strlen(basePath)) return false;
    char dirpath[CROSS_LEN], expand[CROSS_LEN], name[CROSS_LEN];
    strcpy(dirpath,path);
    dirpath[pos-path+1] = 0;
    CFileInfo* dir = FindDirInfo(dirpath,expand);
    CFileInfo* walk = dirBase;
    const char* start = dirpath+strlen(basePath);
    while (walk && *start) {
        const char* split = strchr_dbcs((char *)start,CROSS_FILESPLIT);
        size_t len = split ? (size_t)(split-start) : strlen(start);
        safe_strncpy(name,start,len+1);
        Bits sub = GetLongName(walk,name);
        walk = (sub>=0 && walk->fileList[(size_t)sub]->isDir) ? walk->fileList[(size_t)sub] : nullptr;
        start += split ? len+1 : len;
    }
    return walk==dir;
}

// A deleted file, a removed directory (isDir) or a renamed one leaves the folder by its one entry.
// Dropping the folder would read it again and number the generated short names anew, so a short
// name a program got before would open another file. False when only a read can say: the caller
// drops the folder.
bool DOS_Drive_Cache::RemoveEntry(const char* path, bool isDir) {
    CFileInfo* info;
    if (!TakeEntry(path,isDir,info)) return false;
    DeleteFileInfo(info);
    return true;
}

// A renamed entry goes with what the cache holds under it, so the entries of a renamed directory
// keep their short names, as they keep their places on a DOS disk; a new read would number them
// anew. False when only a read can say: the caller drops the folder.
bool DOS_Drive_Cache::MoveEntry(const char* from, const char* to, bool isDir) {
    CFileInfo* moved;
    if (!TakeEntry(from,isDir,moved)) return false;
    const bool added = AddEntry(to,true,isDir);
    if (added && isDir) {
        // Found through its folder: a lookup of the path itself would read the new directory.
        const char* pos = strrchr_dbcs((char *)to,CROSS_FILESPLIT);
        char dirpath[CROSS_LEN], expand[CROSS_LEN], name[CROSS_LEN];
        strcpy(dirpath,to);
        dirpath[pos-to+1] = 0;
        strcpy(name,pos+1);
        CFileInfo* dir = FindDirInfo(dirpath,expand);
        Bits index = dir ? GetLongName(dir,name) : -1;
        if (index>=0) {
            dir->fileList[(size_t)index]->fileList.swap(moved->fileList);
            dir->fileList[(size_t)index]->longNameList.swap(moved->longNameList);
        }
    }
    DeleteFileInfo(moved);
    return added;
}

bool DOS_Drive_Cache::TakeEntry(const char* path, bool isDir, CFileInfo* &taken) {
    if (!HoldsFolderOf(path)) return false;
    const char* pos = strrchr_dbcs((char *)path,CROSS_FILESPLIT);
    char dirpath[CROSS_LEN], expand[CROSS_LEN], file[CROSS_LEN];
    strcpy(dirpath,path);
    dirpath[pos-path+1] = 0;
    // The name resolves here as it did in GetExpandName for the host's call.
    CFileInfo* dir = FindDirInfo(dirpath,expand);
    if (!dir) return false;
    strcpy(file,pos+1);
    Bits index = GetLongName(dir,file);
    // On a host that tells case apart, the removed short name can still open another file of the
    // folder, under a short name of its own: only a new read makes the two agree.
    for (Bitu i=0; index>=0 && i<dir->fileList.size(); i++) {
        if ((Bits)i!=index && !strcasecmp(dir->fileList[i]->orgname,dir->fileList[(size_t)index]->shortname))
            index = -1;
    }
    if (index<0 || dir->fileList[(size_t)index]->isDir!=isDir) return false;
    CFileInfo* info = dir->fileList[(size_t)index];
    dir->fileList.erase(dir->fileList.begin()+index);
    std::vector<CFileInfo*>::iterator it = std::find(dir->longNameList.begin(),dir->longNameList.end(),info);
    if (it!=dir->longNameList.end()) dir->longNameList.erase(it);
    for (uint32_t i=0; i<MAX_OPENDIRS; i++) {
        if ((dirSearch[i]==dir) && ((Bitu)index<dirSearch[i]->nextEntry))
            dirSearch[i]->nextEntry--;
    }
    // A directory goes with its cached subtree. FindDirInfo leaves save_dir as it was for a path
    // too long to save, so the last folder looked up may be in that subtree.
    if (isDir) save_dir = nullptr;
    taken = info;
    return true;
}

void DOS_Drive_Cache::DeleteEntry(const char* path, bool ignoreLastDir) {
    if (RemoveEntry(path,ignoreLastDir)) return;

    CacheOut(path,ignoreLastDir);
    if (dirSearch[srchNr] && (dirSearch[srchNr]->nextEntry>0)) dirSearch[srchNr]->nextEntry--;

    if (!ignoreLastDir) {
        // Check if there are any open search dir that are affected by this...
        char expand [CROSS_LEN];
        CFileInfo* dir = FindDirInfo(path,expand);
        if (dir) for (uint32_t i=0; i<MAX_OPENDIRS; i++) {
            if ((dirSearch[i]==dir) && (dirSearch[i]->nextEntry>0))
                dirSearch[i]->nextEntry--;
        }
    }
}

void DOS_Drive_Cache::CacheOut(const char* path, bool ignoreLastDir) {
    {FILE*f=fopen("/tmp/dosbox-probe.txt","a"); if(f){fprintf(f,"CacheOut %s ignore=%d\n",path,(int)ignoreLastDir); fclose(f);}}
    char expand[CROSS_LEN] = { 0 };
    CFileInfo* dir;

    if (ignoreLastDir) {
        char tmp[CROSS_LEN] = { 0 };
        int32_t len=0;
        const char* pos = strrchr_dbcs((char *)path,CROSS_FILESPLIT);
        if (pos) len = (int32_t)(pos - path);
        if (len>0) {
            safe_strncpy(tmp,path,len+1);
        } else  {
            strcpy(tmp,path);
        }
        dir = FindDirInfo(tmp,expand);
    } else {
        dir = FindDirInfo(path,expand);
    }
    if (!dir) return;

//  LOG_DEBUG("DIR: Caching out %s : dir %s",expand,dir->orgname);
//  clear cache first?
    for (uint32_t i=0; i<MAX_OPENDIRS; i++) {
        dirSearch[i] = nullptr; //free[i] = true;
    }
    // delete file objects...
    //Maybe check if it is a file and then only delete the file and possibly the long name. instead of all objects in the dir.
    for(uint32_t i=0; i<dir->fileList.size(); i++) {
        if (dirSearch[srchNr]==dir->fileList[i]) dirSearch[srchNr] = nullptr;
        DeleteFileInfo(dir->fileList[i]); dir->fileList[i] = nullptr;
    }
    // clear lists
    dir->fileList.clear();
    dir->longNameList.clear();
    dir->longNameListSorted = true;
    delete dir->spacedNames;
    dir->spacedNames = nullptr;
    save_dir = nullptr;
}

bool DOS_Drive_Cache::IsCachedIn(CFileInfo* curDir) {
    return (curDir->isOverlayDir || curDir->fileList.size()>0);
}


bool DOS_Drive_Cache::GetShortName(const char* fullname, char* shortname) {
    // Get Dir Info
    char expand[CROSS_LEN] = {0};
    CFileInfo* curDir = FindDirInfo(fullname,expand);
    if (!curDir) return false;

    const char* pos = strrchr_dbcs((char *)fullname,CROSS_FILESPLIT);
    if (pos) pos++; else return false;

    std::vector<CFileInfo*>::size_type filelist_size = curDir->longNameList.size();
    if (GCC_UNLIKELY(filelist_size<=0)) return false;

    // The orgname part of the list is not sorted (shortname is)! So we can only walk through it.
    for(Bitu i = 0; i < filelist_size; i++) {
#if defined (WIN32) || defined (OS2)                        /* Win 32 & OS/2*/
        if (strcmp(pos,curDir->longNameList[i]->orgname) == 0) {
#else
        if (strcmp(pos,curDir->longNameList[i]->orgname) == 0) {
#endif
            if (!uselfn && curDir->longNameList[i]->spaced) UpperName(pos,shortname);
            else strcpy(shortname,curDir->longNameList[i]->shortname);
            return true;
        }
    }
    return false;
}

int DOS_Drive_Cache::CompareShortname(const char* compareName, const char* shortName) {
    char const* cpos = strchr(shortName,'~');
    if (cpos) {
/* the following code is replaced as it's not safe when char* is 64 bits */
/*      Bits compareCount1  = (int)cpos - (int)shortName;
        char* endPos        = strchr(cpos,'.');
        Bitu numberSize     = endPos ? int(endPos)-int(cpos) : strlen(cpos);

        char* lpos          = strchr(compareName,'.');
        Bits compareCount2  = lpos ? int(lpos)-int(compareName) : strlen(compareName);
        if (compareCount2>8) compareCount2 = 8;

        compareCount2 -= numberSize;
        if (compareCount2>compareCount1) compareCount1 = compareCount2;
*/
        size_t compareCount1 = strcspn(shortName,"~");
        size_t numberSize    = strcspn(cpos,".");
        size_t compareCount2 = strcspn(compareName,".");
        if(compareCount2 > 8) compareCount2 = 8;
        /* We want
         * compareCount2 -= numberSize;
         * if (compareCount2>compareCount1) compareCount1 = compareCount2;
         * but to prevent negative numbers:
         */
        if(compareCount2 > compareCount1 + numberSize)
            compareCount1 = compareCount2 - numberSize;
        return strncmp(compareName,shortName,compareCount1);
    }
    return strcmp(compareName,shortName);
}

Bitu DOS_Drive_Cache::CreateShortNameID(CFileInfo* curDir, const char* name) {
    std::vector<CFileInfo*>::size_type filelist_size = curDir->longNameList.size();
    if (GCC_UNLIKELY(filelist_size<=0)) return 1;   // shortener IDs start with 1

    Bitu foundNr    = 0;
    Bits low        = 0;
    Bits high       = (Bits)(filelist_size-1);

    while (low<=high) {
        Bits mid = (low+high)/2;
        Bits res = CompareShortname(name,curDir->longNameList[(size_t)mid]->shortname);

        if (res>0)  low  = mid+1; else
        if (res<0)  high = mid-1;
        else {
            // any more same x chars in next entries ?
            ReadIndex* const index = curDir->longNameListSorted ? ReadIndexOf(curDir) : nullptr;
            do {
                if (index) mid = (Bits)index->LastOfPrefix(name,(size_t)mid);
                foundNr = curDir->longNameList[(size_t)mid]->shortNr;
                mid++;
            } while((Bitu)mid<curDir->longNameList.size() && (CompareShortname(name,curDir->longNameList[(size_t)mid]->shortname)==0));
            break;
        }
    }
    return foundNr+1;
}

bool DOS_Drive_Cache::RemoveTrailingDot(char* shortname) {
// remove trailing '.' if no extension is available (Linux compatibility)
    size_t len = strlen(shortname);
    if (len && (shortname[len-1]=='.')) {
        if (len==1) return false;
        if ((len==2) && (shortname[0]=='.')) return false;
        shortname[len-1] = 0;
        return true;
    }
    return false;
}

#define WINE_DRIVE_SUPPORT 1
#if WINE_DRIVE_SUPPORT
//Changes to interact with WINE by supporting their namemangling.
//The code is rather slow, because orglist is unordered, so it needs to be avoided if possible.
//Hence the tests in GetLongFileName


// From the Wine project
static Bits wine_hash_short_file_name( char* name, char* buffer )
{
    static const char hash_chars[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ012345";
    static const char invalid_chars[] = { '*','?','<','>','|','"','+','=',',',';','[',']',' ','\345','~','.',0 };
    char* p;
    char* ext;
    char* end = name + strlen(name);
    char* dst;
    unsigned short hash;
    int i;

    // Compute the hash code of the file name
    for (p = name, hash = 0xbeef; p < end - 1; p++)
        hash = (hash<<3) ^ (hash>>5) ^ tolower(*p) ^ (tolower(p[1]) << 8);
    hash = (hash<<3) ^ (hash>>5) ^ tolower(*p); // Last character


    // Find last dot for start of the extension
    for (p = name + 1, ext = NULL; p < end - 1; p++) if (*p == '.') ext = p;

    // Copy first 4 chars, replacing invalid chars with '_'
    for (i = 4, p = name, dst = buffer; i > 0; i--, p++)
    {
        if (p == end || p == ext) break;
        *dst++ = (*p < 0 || strchr( invalid_chars, *p ) != NULL) ? '_' : toupper(*p);
    }
    // Pad to 5 chars with '~'
    while (i-- >= 0) *dst++ = '~';

    // Insert hash code converted to 3 ASCII chars
    *dst++ = hash_chars[(hash >> 10) & 0x1f];
    *dst++ = hash_chars[(hash >> 5) & 0x1f];
    *dst++ = hash_chars[hash & 0x1f];

    // Copy the first 3 chars of the extension (if any)
    if (ext)
    {
        *dst++ = '.';
        for (i = 3, ext++; (i > 0) && ext < end; i--, ext++)
            *dst++ = (*ext < 0 || strchr( invalid_chars, *ext ) != NULL) ? '_' : toupper(*ext);
    }

    return (Bits)(dst - buffer);
}
#endif

Bits DOS_Drive_Cache::GetLongName(CFileInfo* curDir, char* shortName) {
    std::vector<CFileInfo*>::size_type filelist_size = curDir->fileList.size();
    if (GCC_UNLIKELY(filelist_size<=0)) return -1;

    // Remove dot, if no extension...
    RemoveTrailingDot(shortName);
    // Search long name and return array number of element
    Bits res;
	Bits low	= 0;
	Bits high	= (Bits)(filelist_size-1);
	Bits mid;
	while (low<=high) {
		mid = (low+high)/2;
		res = strcmp(shortName,curDir->fileList[mid]->shortname);
		if (res>0)	low  = mid+1; else
		if (res<0)	high = mid-1; else
		{	// Found
			strcpy(shortName,curDir->fileList[mid]->orgname);
			return mid;
		};
	}
	/* A name DOS holds with a space answers in both modes, as the entry's alias does: the emulator
	 * keeps a path it read in one mode (the current directory, quickrun's and HostAppRun's names)
	 * and uses it in the other */
	if (strchr(shortName,' ') && curDir != spaced_dir) {
		char upper[CROSS_LEN];
		UpperName(shortName,upper);
		const Bits nr = FindSpaced(curDir,upper);
		if (nr>=0) {
			strcpy(shortName,curDir->fileList[(size_t)nr]->orgname);
			return nr;
		}
	}
	if (uselfn && strlen(shortName)) {
		for (Bitu i=0; i<filelist_size; i++) {
			if (!strcasecmp(shortName,curDir->fileList[i]->orgname)) {
				strcpy(shortName,curDir->fileList[i]->orgname);
				return (Bits)i;
		    }
		}
	}

#ifdef WINE_DRIVE_SUPPORT
    if (strlen(shortName) < 8 || shortName[4] != '~' || shortName[5] == '.' || shortName[6] == '.' || shortName[7] == '.') return -1; // not available
    // else it's most likely a Wine style short name ABCD~###, # = not dot  (length at least 8)
    // The above test is rather strict as the following loop can be really slow if filelist_size is large.
    char buff[CROSS_LEN];
    for (Bitu i = 0; i < filelist_size; i++) {
        res = wine_hash_short_file_name(curDir->fileList[i]->orgname,buff);
        buff[res] = 0;
        if (!strcmp(shortName,buff)) {
            // Found
            strcpy(shortName,curDir->fileList[i]->orgname);
            return (Bits)i;
        }
    }
#endif
    // not available
    return -1;
}

/* Whether pattern, a name without wildcards, asks by its alias for the entry the last FindNext
 * gave by its name with a space: it answers to both, so DOS_GetSFNPath reaches a path kept in
 * short form from long names on (the current directory) once they are off */
bool DOS_Drive_Cache::FoundByAlias(const char* pattern) const {
    return foundAlias[0] && !strpbrk(pattern,"*?") && WildFileCmp(foundAlias,pattern);
}

bool DOS_Drive_Cache::RemoveSpaces(char* str) {
// Removes all spaces
    char*   curpos  = str;
    char*   chkpos  = str;
    while (*chkpos!=0) {
        if (*chkpos==' ') chkpos++; else *curpos++ = *chkpos++;
    }
    *curpos = 0;
    return (curpos!=chkpos);
}

// The name a short name is made from, in buffer: orgname upper-cased, spaces removed, the
// characters 8.3 does not allow replaced, leading dots dropped where they would start a long
// extension. Sets name to where it starts and len to the length of its base; true when its form
// alone needs a generated alias.
bool DOS_Drive_Cache::ShortNameBase(const char* orgname, char* buffer, char*& name, Bits& len) {
    bool    createShort = false;
    char*   tmpName     = buffer;

    // Remove Spaces
    strcpy(tmpName,orgname);
    if (IS_PC98_ARCH || isDBCSCP())
        DBCS_upcase(tmpName);
    else
        upcase(tmpName);

    createShort = RemoveSpaces(tmpName);

    // Get Length of filename
    char* pos = strchr(tmpName,'.');
    if (pos) {
        // ignore preceding '.' if extension is longer than "3"
        if (strlen(pos)>4 || (strlen(pos) == strlen(tmpName) && strcmp(tmpName, ".") && strcmp(tmpName, ".."))) {
            while (*tmpName=='.') tmpName++;
            createShort = true;
        }
        pos = strchr(tmpName,'.');
        if (pos)    len = (Bits)(pos - tmpName);
        else        len = (Bits)strlen(tmpName);
    } else {
        len = (Bits)strlen(tmpName);
    }

    if (strcmp(tmpName, ".") && strcmp(tmpName, "..") && filename_not_8x3(tmpName)) {
        createShort = true;
        unsigned int i = 0;
        bool lead = false;
        while (tmpName[i] != 0) {
                if ((tmpName[i]&0xFF)<=32||tmpName[i]==127||tmpName[i]=='"'||tmpName[i]=='+'||tmpName[i]=='='||tmpName[i]==','||tmpName[i]==';'||tmpName[i]==':'||tmpName[i]=='<'||tmpName[i]=='>'||((tmpName[i]=='['||tmpName[i]==']'||tmpName[i]=='|'||tmpName[i]=='\\')&&(!lead||((dos.loaded_codepage==936||IS_PDOSV)&&!gbk)))||tmpName[i]=='?'||tmpName[i]=='*') tmpName[i]='_';
                if (lead) lead = false;
                else if ((IS_PC98_ARCH && shiftjis_lead_byte(tmpName[i]&0xFF)) || (isDBCSCP() && isKanji1_gbk(tmpName[i]&0xFF))) lead = true;
                i++;
        }
    }

    name = tmpName;
    return createShort || (len>8);
}

void DOS_Drive_Cache::CreateShortName(CFileInfo* curDir, CFileInfo* info) {
    char    tmpNameBuffer[CROSS_LEN];
    char*   tmpName;
    Bits    len;
    bool    createShort = ShortNameBase(info->orgname, tmpNameBuffer, tmpName, len);

    ReadIndex* const index = ReadIndexOf(curDir);
    if (!createShort) {
        strcpy(info->shortname,tmpName);
        RemoveTrailingDot(info->shortname);
        // A read asks only the names that are their entries' own: no alias has been made yet.
        if (index) {
            createShort = index->Taken(info->shortname);
            if (!createShort) index->Take(info->shortname);
        } else {
            char buffer[CROSS_LEN];
            strcpy(buffer,tmpName);
            createShort = (GetLongName(curDir,buffer)>=0);
        }
    }

    if (createShort) {
        if (index) index->pending.push_back(info);
        else CreateAlias(curDir, info, tmpName, len);
    }
}

// Whether an entry of curDir has this short name. Outside a read fileList is in strcmp order.
bool DOS_Drive_Cache::ShortNameTaken(CFileInfo* curDir, const char* shortname) {
    ReadIndex* const index = ReadIndexOf(curDir);
    if (index) return index->Taken(shortname);
    const std::vector<CFileInfo*>& list = curDir->fileList;
    const auto it = std::lower_bound(list.begin(), list.end(), shortname,
        [](CFileInfo* const &a, const char* b) { return strcmp(a->shortname,b)<0; });
    return it!=list.end() && !strcmp((*it)->shortname,shortname);
}

// Gives info the alias "NAME~N.EXT" made from tmpName: N is CreateShortNameID's number, or the
// next one whose alias no entry of curDir has.
void DOS_Drive_Cache::CreateAlias(CFileInfo* curDir, CFileInfo* info, const char* tmpName, Bits len) {
    ReadIndex* const index = ReadIndexOf(curDir);
    const char* ext = strrchr(tmpName,'.');
    Bitu nr = CreateShortNameID(curDir,tmpName);
    std::string first;
    for (;;) {
        if (GCC_UNLIKELY(nr > 9999999)) E_Exit("~9999999 same name files overflow");
        char buffer[8];
        sprintf(buffer, "%d", static_cast<unsigned int>(nr));
        // Copy first letters
        Bits tocopy = 0;
        size_t buflen = strlen(buffer);
        if ((size_t)len+buflen+1u>8u) {
            tocopy = (Bits)(8u - buflen - 1u);
            bool lead = false;
            if (IS_PC98_ARCH || isDBCSCP())
                for (int i=0; i<tocopy; i++) {
                    if (lead) lead = false;
                    else if ((IS_PC98_ARCH && shiftjis_lead_byte(tmpName[i]&0xFF)) || (isDBCSCP() && isKanji1_gbk(tmpName[i]&0xFF))) lead = true;
                }
            if (lead) tocopy--;
        }
        else                          tocopy = len;
        safe_strncpy(info->shortname,tmpName,tocopy+1);
        // Copy number
        strcat(info->shortname,"~");
        strcat(info->shortname,buffer);
        // Add (and cut) Extension, if available
        if (ext) {
            strncat(info->shortname,ext,4);
            info->shortname[DOS_NAMELENGTH] = 0;
        }

        char alias[DOS_NAMELENGTH_ASCII];
        strcpy(alias,info->shortname);
        RemoveTrailingDot(alias);
        if (!ShortNameTaken(curDir,alias)) break;
        if (index && first.empty()) {
            first = alias;
            nr = index->NextTry(first,nr);
        } else nr++;
    }
    if (!first.empty()) index->Remember(first,nr+1);
    info->shortNr = nr;

    // keep list sorted for CreateShortNameID to work correctly
    std::vector<CFileInfo*>& aliases = curDir->longNameList;
    std::vector<CFileInfo*>::iterator it = aliases.end();
    if (!aliases.empty() && strcmp(info->shortname,aliases.back()->shortname)<0) {
        // the first alias greater than this one
        if (curDir->longNameListSorted)
            it = std::upper_bound(aliases.begin(), aliases.end(), info, SortByName);
        else
            for (it=aliases.begin(); !(strcmp(info->shortname,(*it)->shortname)<0); ++it) {}
    }
    it = aliases.insert(it,info);
    if (RemoveTrailingDot(info->shortname) && it!=aliases.begin() && strcmp((*(it-1))->shortname,info->shortname)>0)
        curDir->longNameListSorted = false;
    if (index) {
        index->AliasAdded(info->shortname);
        index->Take(info->shortname);
    }
}

// NULL when the expanded path would not fit in CROSS_LEN
DOS_Drive_Cache::CFileInfo* DOS_Drive_Cache::FindDirInfo(const char* path, char* expandedPath) {
    // statics
    static char split[2] = { CROSS_FILESPLIT,0 };
    char        dir  [CROSS_LEN];
    const char* start = path;
    const char*     pos;
    CFileInfo*  curDir = dirBase;
    uint16_t      id;

    if (save_dir && (strcmp(path,save_path)==0)) {
        strcpy(expandedPath,save_expanded);
        return save_dir;
    }

//  LOG_DEBUG("DIR: Find %s",path);

    // Remove base dir path
    start += strlen(basePath);
    strcpy(expandedPath,basePath);

    // hehe, baseDir should be cached in...
    if (!IsCachedIn(curDir)) {
        char work [CROSS_LEN];
        strcpy(work,basePath);
        if (OpenDir(curDir,work,id)) {
            char buffer[CROSS_LEN];
            char *result = nullptr, *lresult = nullptr;
            strcpy(buffer,dirPath);
            ReadDir(id,result,lresult);
            strcpy(dirPath,buffer);
            if (dirSearch[id]) {
                dirSearch[id]->id = MAX_OPENDIRS;
                dirSearch[id] = nullptr;
            }
        }
    }

    do {
//      bool errorcheck = false;
        pos = strchr_dbcs((char *)start,CROSS_FILESPLIT);
        if (pos) { safe_strncpy(dir,start,pos-start+1); /*errorcheck = true;*/ }
        else     { strcpy(dir,start); }

        // Path found
        Bits nextDir = GetLongName(curDir,dir);
        if (strlen(expandedPath)+strlen(dir)+(pos?1:0)>=CROSS_LEN) return nullptr;
        strcat(expandedPath,dir);

        // Error check
/*      if ((errorcheck) && (nextDir<0)) {
            LOG_DEBUG("DIR: Error: %s not found.",expandedPath);
        };
*/
        // Follow Directory
        if ((nextDir>=0) && curDir->fileList[(size_t)nextDir]->isDir) {
            curDir = curDir->fileList[(size_t)nextDir];
            strcpy (curDir->orgname,dir);
            if (!IsCachedIn(curDir)) {
                if (OpenDir(curDir,expandedPath,id)) {
                    char buffer[CROSS_LEN];
					char *result = nullptr, *lresult = nullptr;
                    strcpy(buffer,dirPath);
                    ReadDir(id,result,lresult);
                    strcpy(dirPath,buffer);
                    if (dirSearch[id]) {
                        dirSearch[id]->id = MAX_OPENDIRS;
                        dirSearch[id] = nullptr;
                    }
                }
            }
        }
        if (pos) {
            strcat(expandedPath,split);
            start = pos+1;
        }
    } while (pos);

    // Save last result for faster access next time
    if (strlen(expandedPath) < CROSS_LEN) {
        strcpy(save_path,path);
        strcpy(save_expanded,expandedPath);
        save_dir = curDir;
    }

    return curDir;
}

bool DOS_Drive_Cache::OpenDir(const char* path, uint16_t& id) {
    char expand[CROSS_LEN + LFN_NAMELENGTH] = {0};
    CFileInfo* dir = FindDirInfo(path,expand);
    if (dir && OpenDir(dir,expand,id)) {
        dirSearch[id]->nextEntry = 0;
        return true;
    }
    return false;
}

bool DOS_Drive_Cache::OpenDir(CFileInfo* dir, const char* expand, uint16_t& id) {
    if (strlen(expand)>=CROSS_LEN-1) return false;
    id = GetFreeID(dir);
    dirSearch[id] = dir;
    char expandcopy [CROSS_LEN];
    strcpy(expandcopy,expand);
    // Add "/"
    size_t expandcopylen = strlen(expandcopy);
    if (expandcopylen > 0 && expandcopy[expandcopylen - 1] != CROSS_FILESPLIT) {
        char end[2]={CROSS_FILESPLIT,0};
        strcat(expandcopy,end);
    }
    // open dir
    if (dirSearch[id]) {
        // open dir
        void* dirp = drive->opendir(expandcopy);
        if (dirp || dir->isOverlayDir) {
            // Reset it..
            if (dirp) drive->closedir(dirp);
            strcpy(dirPath,expandcopy);
            return true;
        }
        if (dirSearch[id]) {
            dirSearch[id]->id = MAX_OPENDIRS;
            dirSearch[id] = nullptr;
        }
    }
    return false;
}

char* DOS_Drive_Cache::CreateEntry(CFileInfo* dir, const char* name, const char* sname, bool is_directory, bool skipSort) {
    CFileInfo* info = new CFileInfo;
    strcpy(info->shortname, sname);
	strcpy(info->orgname, name);
    info->shortNr = 0;
    info->isDir = is_directory;

    // Check for long filenames...
    if (sname[0]==0) CreateShortName(dir, info);

    /* A name DOS holds with a space inside is the entry's own too, unless another entry has it: the
     * name 4Eh lists with long file names off. Its alias is made as for any long name and listed
     * with them on, so neither name depends on the mode a folder was read in. */
    char upper[CROSS_LEN];
    if (strchr(name,' ') && (UpperName(name,upper), DOS_ShortNameWithSpace(upper))) {
        if (dir == spaced_dir) info->spaced = spaced_names.insert(upper).second;
        else if (FindSpaced(dir,upper) < 0) {
            info->spaced = true;
            (*dir->spacedNames)[upper] = info->shortname;
        }
    }

    else if (ReadIndex* const index = ReadIndexOf(dir)) index->Take(info->shortname);

    // keep list sorted (so GetLongName works correctly, used by CreateShortName in this routine)
    if (dir->fileList.size()>0 && !skipSort) {
        if (!(strcmp(info->shortname,dir->fileList.back()->shortname)<0)) {
            // append at end of list
            dir->fileList.push_back(info);
        } else {
            bool found = false;
            // look for position where to insert this element
            std::vector<CFileInfo*>::iterator it;
            for (it=dir->fileList.begin(); it!=dir->fileList.end(); ++it) {
                if (strcmp(info->shortname,(*it)->shortname)<0) {
                    found = true;
                    break;
                }
            }
            // Put file in lists
            if (found) dir->fileList.insert(it,info);
            else dir->fileList.push_back(info);
        }
    } else {
        // empty file list, append
        dir->fileList.push_back(info);
    }
	static char sgenname[DOS_NAMELENGTH+1];
	strcpy(sgenname, info->shortname);
	return sgenname;
}

void DOS_Drive_Cache::CopyEntry(CFileInfo* dir, CFileInfo* from) {
    CFileInfo* info = new CFileInfo;
    // just copy things into new fileinfo
    strcpy(info->orgname, from->orgname);
    strcpy(info->shortname, from->shortname);
    info->shortNr = from->shortNr;
    info->isDir = from->isDir;
    info->spaced = from->spaced;

    dir->fileList.push_back(info);
}

bool DOS_Drive_Cache::ReadDir(uint16_t id, char* &result, char * &lresult) {
    // shouldn't happen...
    if (id>=MAX_OPENDIRS) return false;

    if (!IsCachedIn(dirSearch[id])) {
        // Try to open directory
        void* dirp = drive->opendir(dirPath);
        if (!dirp) {
            if (dirSearch[id]) {
                dirSearch[id]->id = MAX_OPENDIRS;
                dirSearch[id] = nullptr;
            }
            return false;
        }
        // Read complete directory
        char dir_name[CROSS_LEN], dir_sname[DOS_NAMELENGTH+1];
        bool is_directory;
        {   // the entries are numbered as read only until the sort
            ReadIndex index(dirSearch[id], readIndex);
            spaced_dir = dirSearch[id];
            spaced_names.clear();
            delete dirSearch[id]->spacedNames;
            dirSearch[id]->spacedNames = nullptr;
            if (drive->read_directory_first(dirp, dir_name, dir_sname, is_directory)) {
                CreateEntry(dirSearch[id], dir_name, dir_sname, is_directory, /*skip search*/true);
                while (drive->read_directory_next(dirp, dir_name, dir_sname, is_directory)) {
                    CreateEntry(dirSearch[id], dir_name, dir_sname, is_directory, /*skip search*/true);
                }
            }
            // Every name that is an entry's own is known: the aliases, in the host's order.
            for (CFileInfo* info : index.pending) {
                char buffer[CROSS_LEN], *name;
                Bits len;
                ShortNameBase(info->orgname, buffer, name, len);
                CreateAlias(dirSearch[id], info, name, len);
            }
            spaced_dir = NULL;
            spaced_names.clear();
        }

        // Insertion skipped sorting, now sort in one go, which should be faster when faced with many files
        std::sort(dirSearch[id]->fileList.begin(), dirSearch[id]->fileList.end(), SortByName);

        // close dir
        drive->closedir(dirp);

        // Info
/*      if (!dirp) {
            LOG_DEBUG("DIR: Error Caching in %s",dirPath);
            return false;
        } else {
            char buffer[128];
            sprintf(buffer,"DIR: Caching in %s (%d Files)",dirPath,dirSearch[srchNr]->fileList.size());
            LOG_DEBUG(buffer);
        };*/
    }
	if (SetResult(dirSearch[id], result, lresult, dirSearch[id]->nextEntry)) return true;
    if (dirSearch[id]) {
        dirSearch[id]->id = MAX_OPENDIRS;
        dirSearch[id] = nullptr;
    }
    return false;
}

bool DOS_Drive_Cache::SetResult(CFileInfo* dir, char* &result, char* &lresult, Bitu entryNr)
{
    static char res[CROSS_LEN] = { 0 };
    static char lres[CROSS_LEN] = { 0 };

    result = res;
    lresult = lres;

    if (entryNr>=dir->fileList.size()) return false;
    CFileInfo* info = dir->fileList[entryNr];
    // copy filename, short version: with long file names off, a name DOS holds with a space
    foundAlias[0] = 0;
    if (!uselfn && info->spaced) {
        UpperName(info->orgname,res);
        strcpy(foundAlias,info->shortname);
    } else strcpy(res,info->shortname);
    strcpy(lres,info->orgname);
    // Set to next Entry
    dir->nextEntry = entryNr+1;
    return true;
}

// FindFirst / FindNext
bool DOS_Drive_Cache::FindFirst(char* path, uint16_t& id, const char* pattern) {
    uint16_t  dirID;
    // Cache directory in
    if (!OpenDir(path,dirID)) return false;

    //Find a free slot.
    //If the next one isn't free, move on to the next, if none is free => reset and assume the worst
    uint16_t local_findcounter = 0;
    while ( local_findcounter < MAX_OPENDIRS ) {
        if (!dirFindFirst[this->nextFreeFindFirst]) break;
        if (++this->nextFreeFindFirst >= MAX_OPENDIRS) this->nextFreeFindFirst = 0; //Wrap around
        local_findcounter++;
    }

    uint16_t  dirFindFirstID = this->nextFreeFindFirst++;
    if (this->nextFreeFindFirst >= MAX_OPENDIRS) this->nextFreeFindFirst = 0; //Increase and wrap around for the next search.

    if (local_findcounter == MAX_OPENDIRS) { //Here is the reset from above.
        // no free slot found...
        LOG(LOG_DOSMISC,LOG_ERROR)("DIRCACHE: FindFirst/Next: All slots full. Resetting");
        // Clear the internal list then.
        dirFindFirstID = 0;
        this->nextFreeFindFirst = 1; //the next free one after this search
        for(Bitu n=0; n<MAX_OPENDIRS;n++) {
            // Clear and reuse slot
            DeleteFileInfo(dirFindFirst[n]);
            dirFindFirst[n]=nullptr;
            dirFindFirstDir[n] = SearchDir();
        }

    }
    dirFindFirst[dirFindFirstID] = new CFileInfo();
    // A reused slot must not be released by an older search handle.
    if (++dirFindFirstGeneration[dirFindFirstID] == 0)
        ++dirFindFirstGeneration[dirFindFirstID];
    dirFindFirst[dirFindFirstID]-> nextEntry    = 0;
    // OpenDir left the directory's host path in dirPath.
    dirFindFirstDir[dirFindFirstID] = SearchDir();
    dirFindFirstDir[dirFindFirstID].path = dirPath;

    // A pattern without wildcards matches one entry at most, unless two entries share a name.
    // Copy that entry alone, picked by the test the drive's FindNext applies, instead of the
    // whole directory. Two or more matches take the copy below: sorting it sets their order.
    if (!strpbrk(pattern,"*?") && strlen(path)+strlen(pattern)+2<=CROSS_LEN) {
        CFileInfo* match = nullptr;
        Bitu matches = 0;
        for (Bitu i=0; i<dirSearch[dirID]->fileList.size() && matches<2; i++) {
            CFileInfo* entry = dirSearch[dirID]->fileList[i];
            /* Every name the entry answers to, as the drive's FindNext tests them: its alias, the
             * name SetResult gives (with long file names off a name DOS holds with a space, upper
             * cased), and its long name. */
            char upper[CROSS_LEN];
            const char* name = entry->shortname;
            if (!uselfn && entry->spaced) { UpperName(entry->orgname,upper); name = upper; }
            if (WildFileCmp(entry->shortname,pattern) || WildFileCmp(name,pattern) || LWildFileCmp(entry->orgname,pattern)) {
                match = entry;
                matches++;
            }
        }
        if (matches<2) {
            CFileInfo* search = dirFindFirst[dirFindFirstID];
            if (match) CopyEntry(search,match);
            // The directory, then the pattern, each with its terminator: what FindNext needs
            // to go on through the directory when it comes with another pattern.
            strcpy(search->orgname,path);
            strcpy(search->orgname+strlen(path)+1,pattern);
            id = dirFindFirstID;
            return true;
        }
    }

    // Copy entries to use with FindNext
    for (Bitu i=0; i<dirSearch[dirID]->fileList.size(); i++) {
        CopyEntry(dirFindFirst[dirFindFirstID],dirSearch[dirID]->fileList[i]);
    }
    SortSearch(dirFindFirst[dirFindFirstID]);

//  LOG(LOG_DOSMISC,LOG_ERROR)("DIRCACHE: FindFirst : %s (ID:%02X)",path,dirFindFirstID);
    id = dirFindFirstID;
    return true;
}

void DOS_Drive_Cache::SortSearch(CFileInfo* search) {
    // Now re-sort the fileList accordingly to output
    switch (sortDirType) {
        case ALPHABETICAL       : break;
//      case ALPHABETICAL       : std::sort(search->fileList.begin(), search->fileList.end(), SortByName);      break;
        case DIRALPHABETICAL    : std::sort(search->fileList.begin(), search->fileList.end(), SortByDirName);       break;
        case ALPHABETICALREV    : std::sort(search->fileList.begin(), search->fileList.end(), SortByNameRev);       break;
        case DIRALPHABETICALREV : std::sort(search->fileList.begin(), search->fileList.end(), SortByDirNameRev);    break;
        case NOSORT             : break;
    }
}

// Gives the search of an exact name the sorted copy of its directory in place of its one entry,
// with nextEntry where a search that held that copy from its FindFirst would be: at the start
// if the entry was not handed out yet, right behind it if it was.
void DOS_Drive_Cache::WidenSearch(uint16_t id) {
    CFileInfo* search = dirFindFirst[id];
    CFileInfo* held = nullptr;
    if (search->nextEntry>0) held = search->fileList[0];
    else if (!search->fileList.empty()) delete search->fileList[0];
    search->fileList.clear();
    search->nextEntry = 0;

    // The path FindFirst was given names the search's directory only until that directory is
    // renamed or removed: then it names none, or another one, and a rename's own path is the
    // one the cache resolves it by since.
    const SearchDir& where = dirFindFirstDir[id];
    const char* dirpath = where.state==SearchDir::RENAMED ? where.path.c_str() : search->orgname;
    uint16_t dirID;
    bool placed = false;
    if (where.state!=SearchDir::REMOVED && OpenDir(dirpath,dirID)) {
        for (Bitu i=0; i<dirSearch[dirID]->fileList.size(); i++) {
            CFileInfo* entry = dirSearch[dirID]->fileList[i];
            if (held && !placed && !strcmp(entry->shortname,held->shortname) && !strcmp(entry->orgname,held->orgname)) {
                search->fileList.push_back(held);
                placed = true;
            } else {
                CopyEntry(search,entry);
            }
        }
    }
    search->orgname[0] = 0;
    // An entry the directory has lost since keeps its place in the order.
    if (held && !placed) search->fileList.push_back(held);
    SortSearch(search);
    if (held) search->nextEntry = (Bitu)(std::find(search->fileList.begin(),search->fileList.end(),held)-search->fileList.begin())+1;
}

bool DOS_Drive_Cache::FindNext(uint16_t id, char* &result, char* &lresult, const char* pattern) {
    // out of range ?
    if ((id>=MAX_OPENDIRS) || !dirFindFirst[id]) {
        LOG(LOG_DOSMISC,LOG_ERROR)("DIRCACHE: FindFirst/Next failure : ID out of range: %04X",id);
        return false;
    }
    // The search of an exact name holds one entry (see FindFirst) and has nothing more for that
    // name. Any other pattern goes on through the directory.
    CFileInfo* search = dirFindFirst[id];
    if (search->orgname[0] && strcmp(search->orgname+strlen(search->orgname)+1,pattern)) WidenSearch(id);
    if (!SetResult(dirFindFirst[id], result, lresult, dirFindFirst[id]->nextEntry)) {
        // free slot
        DeleteFileInfo(dirFindFirst[id]); dirFindFirst[id] = nullptr;
        dirFindFirstDir[id] = SearchDir();
        return false;
    }
    return true;
}

void DOS_Drive_Cache::FindClose(uint16_t id, uint32_t generation) {
    if (id >= MAX_OPENDIRS || !dirFindFirst[id] ||
        dirFindFirstGeneration[id] != generation)
        return;
    DeleteFileInfo(dirFindFirst[id]);
    dirFindFirst[id] = nullptr;
}

// DOS reads on in a search's directory by its place on the disk: under its new name once it is
// renamed, and once it is removed in its freed cluster, which holds . and .. alone. So a rename
// or a removal on the host moves the record of every search open in that directory or below it.
static bool search_in(const std::string& searched, const char* dir, size_t len) {
    return searched.size()>len && !searched.compare(0,len,dir) && searched[len]==CROSS_FILESPLIT;
}

void DOS_Drive_Cache::SearchesRenamed(const char* from, const char* to) {
    const size_t len = strlen(from);
    for (uint16_t i=0; i<MAX_OPENDIRS; i++) {
        SearchDir& dir = dirFindFirstDir[i];
        if (!dirFindFirst[i] || dir.state==SearchDir::REMOVED || !search_in(dir.path,from,len)) continue;
        dir.path.replace(0,len,to);
        dir.state = SearchDir::RENAMED;
    }
}

// A search of an exact name in dir or below it reads its directory by the path FindFirst was
// given, which a rename of dir takes away: once the rename went through, it is widened by the
// path SearchesRenamed left it with.
void DOS_Drive_Cache::WidenSearchesIn(const char* dir) {
    const size_t len = strlen(dir);
    for (uint16_t i=0; i<MAX_OPENDIRS; i++) {
        if (dirFindFirst[i] && dirFindFirst[i]->orgname[0] && dirFindFirstDir[i].state==SearchDir::RENAMED
            && search_in(dirFindFirstDir[i].path,dir,len)) WidenSearch(i);
    }
}

// date and time are the removed directory's, which its . and .. carry from then on.
void DOS_Drive_Cache::SearchesRemoved(const char* dir, uint16_t date, uint16_t time) {
    const size_t len = strlen(dir);
    for (uint16_t i=0; i<MAX_OPENDIRS; i++) {
        SearchDir& found = dirFindFirstDir[i];
        if (!dirFindFirst[i] || found.state==SearchDir::REMOVED || !search_in(found.path,dir,len)) continue;
        found.state = SearchDir::REMOVED;
        found.date = date;
        found.time = time;
    }
}

// The host path a search reads its directory by since a rename moved it; nullptr while the path
// the search was given still names it, and for a removed one.
const char* DOS_Drive_Cache::RenamedSearchDir(uint16_t id) {
    if (id>=MAX_OPENDIRS || !dirFindFirst[id] || dirFindFirstDir[id].state!=SearchDir::RENAMED) return nullptr;
    return dirFindFirstDir[id].path.c_str();
}

bool DOS_Drive_Cache::RemovedSearchDir(uint16_t id, uint16_t& date, uint16_t& time) {
    if (id>=MAX_OPENDIRS || !dirFindFirst[id] || dirFindFirstDir[id].state!=SearchDir::REMOVED) return false;
    date = dirFindFirstDir[id].date;
    time = dirFindFirstDir[id].time;
    return true;
}

void DOS_Drive_Cache::ClearFileInfo(CFileInfo *dir) {
    for(uint32_t i=0; i<dir->fileList.size(); i++) {
        if (CFileInfo *info = dir->fileList[i])
            ClearFileInfo(info);
    }
    if (dir->id != MAX_OPENDIRS) {
        dirSearch[dir->id] = nullptr;
        dir->id = MAX_OPENDIRS;
    }
}

void DOS_Drive_Cache::DeleteFileInfo(CFileInfo *dir) {
    if (dir)
        ClearFileInfo(dir);
    delete dir;
}
