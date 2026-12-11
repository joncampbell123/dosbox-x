#include "config.h"

#if defined(C_KIOSK)

#include "kiosk_media_bridge.h"
#include "dosbox.h"
#include "dos_inc.h"
#include "bios_disk.h"
#include "ide.h"
#include "logging.h"
#include "../../dos/drives.h"
#include "../../dos/cdrom.h"

#include <cctype>
#include <cstdio>
#include <cstring>

extern int swapInDisksSpecificDrive;
bool MSCDEX_HasDrive(char driveLetter);
uint8_t MSCDEX_GetSubUnit(char driveLetter);
void MSCDEX_ReplaceDrive(CDROM_Interface* cdrom, uint8_t subUnit);
bool GetMSCDEXDrive(unsigned char drive_letter, CDROM_Interface** ret_cdrom);
int CDROM_AllocateInterface(const char* physicalPath, int forceCD, uint16_t numDrive, CDROM_Interface** cdrom);

namespace {

// Set by EjectDriveMedia, cleared by a successful insert: the drive reports no active image
bool kiosk_drive_ejected[DOS_DRIVES] = {};

// An ejected floppy's images, taken out of DriveManager's swap chain and the BIOS swap list so
// upstream code (the swap-disk action, IMGMOUNT's InitializeDrive) can't put them back. They
// keep their references: open DOS files still point at the drive objects.
struct EjectedFloppyShelf {
    std::vector<DOS_Drive*> disks;  // DriveManager chain, in order
    uint32_t current_disk = 0;
    std::vector<imageDisk*> swaps;  // diskSwap[] entries, in order (each holds one reference)
    int32_t swap_position = 0;      // Index into swaps
};
EjectedFloppyShelf shelves[2];

std::string StripWriteProtectPrefix(const std::string& path) {
    if (path.size() > 1 && path[0] == ':' && path[1] != '\\' && path[1] != '/') {
        return path.substr(1);
    }
    return path;
}

std::string ExtractDriveHostPath(DOS_Drive* drv, int drive) {
    if (drv != NULL) {
        fatDrive* fdp = dynamic_cast<fatDrive*>(drv);
        if (fdp != NULL && fdp->loadedDisk != NULL && !fdp->loadedDisk->diskname.empty()) {
            return StripWriteProtectPrefix(fdp->loadedDisk->diskname);
        }
        const char* info = drv->GetInfo();
        if (info != NULL && *info != '\0') {
            if (strncmp(info, "isoDrive ", 9) == 0) {
                return StripWriteProtectPrefix(std::string(info + 9));
            }
            if (strncmp(info, "fatDrive ", 9) == 0) {
                return StripWriteProtectPrefix(std::string(info + 9));
            }
            if (strncmp(info, "local directory ", 16) == 0) {
                return std::string(info + 16);
            }
        }
    }
    if (drive >= 0 && drive < MAX_DISK_IMAGES && imageDiskList[drive] != NULL && !imageDiskList[drive]->diskname.empty()) {
        return StripWriteProtectPrefix(imageDiskList[drive]->diskname);
    }
    return std::string();
}

bool PathsEqual(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        char ca = (a[i] == '\\') ? '/' : a[i];
        char cb = (b[i] == '\\') ? '/' : b[i];
#if defined(WIN32)
        ca = (char)tolower((unsigned char)ca);
        cb = (char)tolower((unsigned char)cb);
#endif
        if (ca != cb) return false;
    }
    return true;
}

// The diskSwap[] entries that belong to this floppy drive (the kiosk only adds to the list when
// it is free or already bound to the drive)
bool SwapListBelongsTo(int drive) {
    return swapInDisksSpecificDrive == drive;
}

void SyncEjectedCDROM(unsigned char drive_index) {
    if (drive_index >= DOS_DRIVES) return;
    if (Drives[drive_index] != NULL) {
        isoDrive* iso = dynamic_cast<isoDrive*>(Drives[drive_index]);
        if (iso != NULL) {
            iso->KioskSyncCDROMRef();
        }
        Drives[drive_index]->EmptyCache();
    }
}

} // namespace

// Moves a floppy drive's DriveManager chain onto its shelf. Drives[drive] must not keep pointing
// into it: with the DOS kernel disabled (after BOOT) the eject leaves Drives[] alone, and a guest
// reboot would then free the shelved disk as an unmanaged drive (UnmountDrive -> UnMount).
static void ShelveChain(int drive, std::vector<DOS_Drive*>& chain, uint32_t& current) {
    if (chain.empty()) return;
    EjectedFloppyShelf& shelf = shelves[drive];
    for (size_t i = 0; i < chain.size(); ++i) {
        if (Drives[drive] == chain[i]) Drives[drive] = NULL;
    }
    if (shelf.disks.empty()) shelf.current_disk = current;
    else shelf.current_disk = (uint32_t)shelf.disks.size() + current;
    shelf.disks.insert(shelf.disks.end(), chain.begin(), chain.end());
    chain.clear();
    current = 0;
}

// Moves the floppy drive's diskSwap[] entries onto its shelf
static void ShelveSwapList(int drive) {
    EjectedFloppyShelf& shelf = shelves[drive];
    if (SwapListBelongsTo(drive)) {
        const size_t before = shelf.swaps.size();
        int32_t position = 0;
        for (int i = 0; i < MAX_SWAPPABLE_DISKS; ++i) {
            if (diskSwap[i] == NULL) continue;
            if (i == swapPosition) position = (int32_t)(shelf.swaps.size() - before);
            shelf.swaps.push_back(diskSwap[i]); // The list's reference moves with it
            diskSwap[i] = NULL;
        }
        if (shelf.swaps.size() > before) shelf.swap_position = (int32_t)before + position;
        swapPosition = 0;
    }
}

// Puts a floppy drive's shelf back: the chain after whatever upstream mounted since, and the
// swap-list entries into free slots. Entries that don't fit (the list is full or bound to the
// other drive) stay on the shelf with their reference.
static void UnshelveFloppy(int drive, std::vector<DOS_Drive*>& chain, uint32_t& current) {
    EjectedFloppyShelf& shelf = shelves[drive];
    if (!shelf.disks.empty()) {
        if (chain.empty()) current = shelf.current_disk;
        chain.insert(chain.end(), shelf.disks.begin(), shelf.disks.end());
        shelf.disks.clear();
        shelf.current_disk = 0;
    }
    if (!shelf.swaps.empty()) {
        const bool list_free = (swapInDisksSpecificDrive == -1 || swapInDisksSpecificDrive == drive);
        int restored_position = -1;
        std::vector<imageDisk*> unplaced;
        int32_t unplaced_position = 0;
        for (size_t s = 0; s < shelf.swaps.size(); ++s) {
            int slot = -1;
            if (list_free) {
                for (int i = 0; i < MAX_SWAPPABLE_DISKS; ++i) {
                    if (diskSwap[i] == NULL) { slot = i; break; }
                }
            }
            if (slot < 0) {
                if ((int32_t)s == shelf.swap_position) unplaced_position = (int32_t)unplaced.size();
                unplaced.push_back(shelf.swaps[s]);
                continue;
            }
            diskSwap[slot] = shelf.swaps[s];
            swapInDisksSpecificDrive = drive;
            if ((int32_t)s == shelf.swap_position) restored_position = slot;
        }
        if (restored_position >= 0) swapPosition = restored_position;
        shelf.swaps.swap(unplaced);
        shelf.swap_position = unplaced_position;
    }
}

// Appends the host paths of disks to paths, skipping ones already listed
static void AppendDrivePaths(const std::vector<DOS_Drive*>& disks, std::vector<std::string>& paths) {
    for (size_t i = 0; i < disks.size(); ++i) {
        const std::string p = ExtractDriveHostPath(disks[i], -1);
        if (p.empty()) continue;
        bool listed = false;
        for (size_t j = 0; j < paths.size() && !listed; ++j) listed = PathsEqual(paths[j], p);
        if (!listed) paths.push_back(p);
    }
}

static void AppendImagePath(const imageDisk* disk, std::vector<std::string>& paths) {
    if (disk == NULL || disk->diskname.empty()) return;
    const std::string p = StripWriteProtectPrefix(disk->diskname);
    for (size_t j = 0; j < paths.size(); ++j) {
        if (PathsEqual(paths[j], p)) return;
    }
    paths.push_back(p);
}

int KioskMediaBridge::GetSlotCount(int drive) {
    if (drive < 0 || drive >= DOS_DRIVES) return 0;
    if (!DriveManager::driveInfos[drive].disks.empty()) {
        return (int)DriveManager::driveInfos[drive].disks.size();
    }
    if (drive < 2 && !shelves[drive].disks.empty()) return (int)shelves[drive].disks.size();
    if (drive < 2 && SwapListBelongsTo(drive)) {
        int count = 0;
        for (int i = 0; i < MAX_SWAPPABLE_DISKS; ++i) {
            if (diskSwap[i] != NULL) ++count;
        }
        if (count > 0) return count;
    }
    if (drive < 2 && !shelves[drive].swaps.empty()) return (int)shelves[drive].swaps.size();
    if (drive < MAX_DISK_IMAGES && imageDiskList[drive] != NULL) return 1;
    if (Drives[drive] != NULL) return 1;
    return 0;
}

int KioskMediaBridge::GetCurrentSlot(int drive) {
    if (drive < 0 || drive >= DOS_DRIVES) return 0;
    if (!DriveManager::driveInfos[drive].disks.empty()) {
        return (int)DriveManager::driveInfos[drive].currentDisk;
    }
    if (drive < 2 && !shelves[drive].disks.empty()) return (int)shelves[drive].current_disk;
    if (drive < 2 && SwapListBelongsTo(drive) && swapPosition >= 0 && swapPosition < MAX_SWAPPABLE_DISKS) {
        // The live list, unless it is empty because its entries are on the shelf
        for (int i = 0; i < MAX_SWAPPABLE_DISKS; ++i) {
            if (diskSwap[i] != NULL) return (int)swapPosition;
        }
    }
    if (drive < 2 && !shelves[drive].swaps.empty()) return (int)shelves[drive].swap_position;
    return 0;
}

std::string KioskMediaBridge::GetActiveDiskPath(int drive) {
    if (drive < 0 || drive >= DOS_DRIVES) return std::string();
    if (kiosk_drive_ejected[drive]) return std::string();
    if (drive < 2 && imageDiskList[drive] != NULL && !imageDiskList[drive]->diskname.empty()) {
        return StripWriteProtectPrefix(imageDiskList[drive]->diskname);
    }
    if (Drives[drive] != NULL) {
        std::string p = ExtractDriveHostPath(Drives[drive], drive);
        if (!p.empty()) return p;
    }
    const DriveManager::DriveInfo& info = DriveManager::driveInfos[drive];
    if (!info.disks.empty() && info.currentDisk < info.disks.size()) {
        return ExtractDriveHostPath(info.disks[info.currentDisk], drive);
    }
    return std::string();
}

std::vector<std::string> KioskMediaBridge::GetDrivePaths(int drive) {
    std::vector<std::string> paths;
    if (drive < 0 || drive >= DOS_DRIVES) return paths;

    // The live chain, then shelved disks (an ejected image stays selectable in the caddy even
    // after upstream mounted another one on the drive)
    AppendDrivePaths(DriveManager::driveInfos[drive].disks, paths);
    if (drive < 2) AppendDrivePaths(shelves[drive].disks, paths);
    if (!paths.empty()) return paths;

    if (drive < 2 && SwapListBelongsTo(drive)) {
        for (int i = 0; i < MAX_SWAPPABLE_DISKS; ++i) AppendImagePath(diskSwap[i], paths);
    }
    if (drive < 2) {
        for (size_t i = 0; i < shelves[drive].swaps.size(); ++i) AppendImagePath(shelves[drive].swaps[i], paths);
    }

    if (paths.empty()) {
        std::string active = GetActiveDiskPath(drive);
        if (!active.empty()) paths.push_back(active);
    }
    return paths;
}

bool KioskMediaBridge::AppendAndSwapDisk(int drive, const std::string& host_path, bool is_cdrom, bool write_protected) {
    if (drive < 0 || drive >= DOS_DRIVES || host_path.empty()) return false;

    const std::string clean_path = StripWriteProtectPrefix(host_path);
    std::vector<DOS_Drive*>& disks = DriveManager::driveInfos[drive].disks;
    uint32_t& current_disk = DriveManager::driveInfos[drive].currentDisk;

    if (!is_cdrom) {
        if (drive >= 2) return false;

        // An ejected image's slot is reused: put the shelf back before looking for it. A failed
        // insert puts back exactly what was there before, so an image the guest mounted on the
        // drive since the eject stays mounted and the ejected ones stay on the shelf. Nothing
        // else changes between the unshelve and a failure return: fail_insert is only valid
        // before the first write below (AppendDisk, imageDiskList, diskSwap).
        const size_t chain_before = disks.size();
        const uint32_t current_before = current_disk;
        const EjectedFloppyShelf shelf_before = shelves[drive];
        imageDisk* swaps_before[MAX_SWAPPABLE_DISKS];
        for (int i = 0; i < MAX_SWAPPABLE_DISKS; ++i) swaps_before[i] = diskSwap[i];
        const int32_t swap_position_before = swapPosition;
        const int swap_drive_before = swapInDisksSpecificDrive;
        UnshelveFloppy(drive, disks, current_disk);
        auto fail_insert = [&]() {
            disks.resize(chain_before);
            current_disk = current_before;
            for (int i = 0; i < MAX_SWAPPABLE_DISKS; ++i) diskSwap[i] = swaps_before[i];
            swapPosition = swap_position_before;
            swapInDisksSpecificDrive = swap_drive_before;
            shelves[drive] = shelf_before; // The references moved back with the entries
            return false;
        };

        bool effective_wp = write_protected;

        // Check already-mounted DriveManager slots BEFORE any fopen() call:
        // on Windows, IMGMOUNT opens floppy images via fopen_lock() with dwShareMode=0
        // (exclusive lock), so re-opening an already-mounted image with fopen() fails.
        bool mounted_via_fat = false;
        if (!dos_kernel_disabled && (!disks.empty() || dos.tables.mediaid != 0)) {
            int existing_idx = -1;
            for (size_t i = 0; i < disks.size(); ++i) {
                if (PathsEqual(ExtractDriveHostPath(disks[i], -1), clean_path)) {
                    existing_idx = (int)i;
                    break;
                }
            }

            if (existing_idx >= 0) {
                if ((int)current_disk != existing_idx && disks.size() > 1) {
                    DriveManager::CycleDisks(drive, true, false, (unsigned int)(existing_idx + 1));
                } else {
                    current_disk = (uint32_t)existing_idx;
                    Drives[drive] = disks[existing_idx];
                }
                if (Drives[drive] != NULL) {
                    fatDrive* fdp = dynamic_cast<fatDrive*>(Drives[drive]);
                    if (fdp != NULL && fdp->loadedDisk != NULL && fdp->loadedDisk->kiosk_host_readonly) {
                        effective_wp = true;
                    }
                    Drives[drive]->readonly = effective_wp;
                    Drives[drive]->Activate();
                    Drives[drive]->UpdateDPB(drive);
                    Drives[drive]->EmptyCache();
                    Drives[drive]->MediaChange();
                    if (fdp != NULL && fdp->loadedDisk != NULL && imageDiskList[drive] != fdp->loadedDisk) {
                        if (imageDiskList[drive] != NULL) imageDiskList[drive]->Release();
                        imageDiskList[drive] = fdp->loadedDisk;
                        imageDiskList[drive]->Addref();
                    }
                }
                mounted_via_fat = true;
            } else {
                // Open writable on the host whenever possible so runtime WP toggle can unlock later;
                // enforce logical write protection via fatDrive::readonly and FDC/imageDisk flags.
                std::vector<std::string> opts;
                fatDrive* new_fd = new fatDrive(clean_path.c_str(), 0, 0, 0, 0, opts);
                if (new_fd != NULL && new_fd->created_successfully && new_fd->loadedDisk != NULL) {
                    const bool host_ro = new_fd->readonly;
                    new_fd->loadedDisk->kiosk_host_readonly = host_ro;
                    if (host_ro) {
                        effective_wp = true;
                    }
                    new_fd->readonly = effective_wp;
                    new_fd->loadedDisk->kiosk_write_protected = effective_wp;
                    const bool was_empty = disks.empty();
                    DriveManager::AppendDisk(drive, new_fd);
                    if (was_empty) {
                        DriveManager::InitializeDrive(drive);
                    } else {
                        unsigned int new_pos = (unsigned int)disks.size();
                        DriveManager::CycleDisks(drive, true, false, new_pos);
                    }
                    Drives[drive] = new_fd;
                    if (imageDiskList[drive] != new_fd->loadedDisk) {
                        if (imageDiskList[drive] != NULL) imageDiskList[drive]->Release();
                        imageDiskList[drive] = new_fd->loadedDisk;
                        imageDiskList[drive]->Addref();
                    }
                    Drives[drive]->Activate();
                    Drives[drive]->UpdateDPB(drive);
                    Drives[drive]->EmptyCache();
                    Drives[drive]->MediaChange();
                    mounted_via_fat = true;
                } else {
                    delete new_fd;
                }
            }
        }

        if (!mounted_via_fat) {
            int existing_swap = -1;
            if (SwapListBelongsTo(drive)) {
                for (int i = 0; i < MAX_SWAPPABLE_DISKS; ++i) {
                    if (diskSwap[i] != NULL && PathsEqual(StripWriteProtectPrefix(diskSwap[i]->diskname), clean_path)) {
                        existing_swap = i;
                        break;
                    }
                }
            }

            if (existing_swap >= 0) {
                swapPosition = existing_swap;
                if (imageDiskList[drive] != NULL) imageDiskList[drive]->Release();
                imageDiskList[drive] = diskSwap[existing_swap];
                imageDiskList[drive]->Addref();
                if (imageDiskList[drive]->kiosk_host_readonly) {
                    effective_wp = true;
                }
            } else {
                // Always try writable host stream first so logical WP can be toggled off later;
                // fall back to "rb" only when the host file itself is read-only.
                bool host_ro = false;
                FILE* fp = fopen(clean_path.c_str(), "rb+");
                if (!fp) {
                    fp = fopen(clean_path.c_str(), "rb");
                    if (fp) {
                        host_ro = true;
                        effective_wp = true;
                    }
                }
                if (!fp) {
                    LOG_MSG("KIOSK DriveManager: Cannot open raw floppy image '%s'", clean_path.c_str());
                    return fail_insert();
                }
                fseek(fp, 0, SEEK_END);
                long fsz = ftell(fp);
                fseek(fp, 0, SEEK_SET);
                if (fsz <= 0) {
                    fclose(fp);
                    return fail_insert();
                }
                imageDisk* new_disk = new imageDisk(fp, clean_path.c_str(), (uint64_t)fsz, false);
                new_disk->drvnum = (unsigned int)drive;
                new_disk->kiosk_host_readonly = host_ro;
                new_disk->kiosk_write_protected = effective_wp;

                if (imageDiskList[drive] != NULL) imageDiskList[drive]->Release();
                imageDiskList[drive] = new_disk;
                imageDiskList[drive]->Addref();

                if (swapInDisksSpecificDrive == -1 || swapInDisksSpecificDrive == drive) {
                    swapInDisksSpecificDrive = drive;
                    for (int i = 0; i < MAX_SWAPPABLE_DISKS; ++i) {
                        if (diskSwap[i] == NULL) {
                            diskSwap[i] = new_disk;
                            new_disk->Addref();
                            swapPosition = i;
                            break;
                        }
                    }
                }
            }

            // Keep integrated-DOS drive view consistent: do not leave a stale fatDrive
            // bound to Drives[drive] when a raw/non-FAT floppy image is mounted.
            if (!dos_kernel_disabled && Drives[drive] != NULL) {
                Drives[drive]->EmptyCache();
                Drives[drive] = NULL;
            }
            // The chain unshelved above is not what the drive holds now: shelve it again, so
            // upstream's swap action can't bring a FAT disk back over the raw one
            ShelveChain(drive, disks, current_disk);
        }

        if (imageDiskList[drive] != NULL) {
            imageDiskList[drive]->kiosk_write_protected = effective_wp;
        }
        kiosk_drive_ejected[drive] = false;
        updateFloppyDPT();
        FDC_AssignINT13Disk((unsigned char)drive);
        FDC_NotifyDiskSwap(drive, 100.0, effective_wp);
        return true;
    }

    // Optical CD-ROM hot-swap (D:, E:, etc.)
    FILE* cd_fp = fopen(clean_path.c_str(), "rb");
    if (!cd_fp) {
        LOG_MSG("KIOSK DriveManager: Cannot open CD-ROM image '%s'", clean_path.c_str());
        return false;
    }
    fclose(cd_fp);

    int existing_cd_idx = -1;
    for (size_t i = 0; i < disks.size(); ++i) {
        if (PathsEqual(ExtractDriveHostPath(disks[i], -1), clean_path)) {
            existing_cd_idx = (int)i;
            break;
        }
    }

    if (existing_cd_idx >= 0) {
        DOS_Drive* old_disk = Drives[drive];
        DOS_Drive* new_disk = disks[existing_cd_idx];
        current_disk = (uint32_t)existing_cd_idx;
        if (old_disk != NULL && new_disk != old_disk) {
            strcpy(new_disk->curdir, old_disk->curdir);
        }
        new_disk->Activate();
        if (!dos_kernel_disabled) new_disk->UpdateDPB(drive);
        Drives[drive] = new_disk;
        Drives[drive]->EmptyCache();
        kiosk_drive_ejected[drive] = false;
        NotifyATAPIMediaChange((unsigned char)drive, 250.0);
        return true;
    }

    int error = -1;
    std::vector<std::string> options;
    const bool had_mscdex = MSCDEX_HasDrive((char)('A' + drive));
    if (dos_kernel_disabled && !had_mscdex) {
        // REAL_HDD_BOOT without a boot-time CD-ROM in MSCDEX: mount directly onto ATAPI IDE
        const bool ok = MountATAPIMedia((unsigned char)drive, clean_path.c_str(), 250.0);
        if (ok) kiosk_drive_ejected[drive] = false;
        return ok;
    }

    isoDrive* new_cd = new isoDrive((char)('A' + drive), clean_path.c_str(), 0xF8, error, options);
    if (error != 0) {
        delete new_cd;
        if (dos_kernel_disabled) {
            const bool ok = MountATAPIMedia((unsigned char)drive, clean_path.c_str(), 250.0);
            if (ok) kiosk_drive_ejected[drive] = false;
            return ok;
        }
        return false;
    }

    DOS_Drive* prev_drive = Drives[drive];
    const uint32_t prev_slot = current_disk;

    DriveManager::AppendDisk(drive, new_cd);
    current_disk = (uint32_t)(disks.size() - 1);
    if (prev_drive != NULL) {
        strcpy(new_cd->curdir, prev_drive->curdir);
    }
    Drives[drive] = new_cd;
    new_cd->Activate();
    if (!dos_kernel_disabled) new_cd->UpdateDPB(drive);
    new_cd->EmptyCache();

    if (!had_mscdex) {
        signed char ide_idx = -1;
        bool slave = false;
        IDE_Auto(ide_idx, slave);
        if (ide_idx >= 0) {
            IDE_CDROM_Attach(ide_idx, slave, (unsigned char)drive);
        }
    }

    if (!MountATAPIMedia((unsigned char)drive, clean_path.c_str(), 250.0)) {
        disks.pop_back();
        current_disk = prev_slot;
        Drives[drive] = prev_drive;
        delete new_cd;
        if (prev_drive != NULL) {
            prev_drive->Activate();
            if (!dos_kernel_disabled) prev_drive->UpdateDPB(drive);
            prev_drive->EmptyCache();
        }
        return false;
    }

    kiosk_drive_ejected[drive] = false;
    return true;
}

bool KioskMediaBridge::EjectDriveMedia(int drive, bool is_cdrom) {
    if (drive < 0 || drive >= DOS_DRIVES) return false;
    if (!is_cdrom) {
        if (drive >= 2) return false;
        if (imageDiskList[drive] != NULL) {
            imageDiskList[drive]->Release();
            imageDiskList[drive] = NULL;
        }
        if (!dos_kernel_disabled && Drives[drive] != NULL) {
            Drives[drive]->EmptyCache();
            Drives[drive] = NULL;
        }
        ShelveChain(drive, DriveManager::driveInfos[drive].disks, DriveManager::driveInfos[drive].currentDisk);
        ShelveSwapList(drive);
        kiosk_drive_ejected[drive] = true;
        FDC_NotifyDiskEject(drive);
        return true;
    }
    const bool ok = EjectATAPIMedia((unsigned char)drive);
    if (ok) {
        kiosk_drive_ejected[drive] = true;
    }
    return ok;
}

bool KioskMediaBridge::SetFloppyWriteProtect(int drive, bool write_protected) {
    if (drive < 0 || drive >= 2) return false;
    if (!write_protected) {
        if (imageDiskList[drive] != NULL && imageDiskList[drive]->kiosk_host_readonly) {
            return false;
        }
        if (Drives[drive] != NULL) {
            fatDrive* fdp = dynamic_cast<fatDrive*>(Drives[drive]);
            if (fdp != NULL && fdp->loadedDisk != NULL && fdp->loadedDisk->kiosk_host_readonly) {
                return false;
            }
        }
    }
    FDC_SetWriteProtected(drive, write_protected);
    if (imageDiskList[drive] != NULL) {
        imageDiskList[drive]->kiosk_write_protected = write_protected;
    }
    if (Drives[drive] != NULL) {
        Drives[drive]->readonly = write_protected;
    }
    return true;
}

bool KioskMediaBridge::MountATAPIMedia(unsigned char drive_index, const char* host_path, double tray_delay_ms) {
    IDE_KioskATAPI atapi;
    if (!IDE_KioskFindATAPI(drive_index, /*create=*/true, atapi)) return false;

    CDROM_Interface* new_cdrom = NULL;
    if (GetMSCDEXDrive(drive_index, &new_cdrom) && new_cdrom != NULL &&
        new_cdrom->class_id != CDROM_Interface::ID_FAKE) {
        IDE_KioskSetMedia(atapi, new_cdrom, /*mscdex=*/true);
    } else {
        if (new_cdrom != NULL) {
            new_cdrom->Release();
            new_cdrom = NULL;
        }
        if (host_path != NULL && *host_path != '\0') {
            if (CDROM_AllocateInterface(host_path, -1, 0xFFFF, &new_cdrom) == 0 && new_cdrom != NULL) {
                IDE_KioskSetMedia(atapi, new_cdrom, /*mscdex=*/false);
            } else {
                return false;
            }
        }
    }

    IDE_KioskStartTray(atapi, tray_delay_ms);
    LOG_MSG("KIOSK IDE: Mounted ATAPI media '%s' on Drive %c: (delay=%.1fms)",
        host_path ? host_path : "", 'A' + drive_index, tray_delay_ms);
    return true;
}

bool KioskMediaBridge::NotifyATAPIMediaChange(unsigned char drive_index, double tray_delay_ms) {
    IDE_KioskATAPI atapi;
    if (!IDE_KioskFindATAPI(drive_index, /*create=*/true, atapi)) return false;

    CDROM_Interface* cdrom = NULL;
    if (GetMSCDEXDrive(drive_index, &cdrom) && cdrom != NULL) {
        IDE_KioskSetMedia(atapi, cdrom, /*mscdex=*/true); /* GetMSCDEXDrive already called Addref() */
    }

    IDE_KioskStartTray(atapi, tray_delay_ms);
    LOG_MSG("KIOSK IDE: Scheduled ATAPI media change on Drive %c: (delay=%.1fms)", 'A' + drive_index, tray_delay_ms);
    return true;
}

bool KioskMediaBridge::EjectATAPIMedia(unsigned char drive_index) {
    IDE_KioskATAPI atapi;
    const bool has_atapi = IDE_KioskFindATAPI(drive_index, /*create=*/false, atapi);
    const char drv_letter = (char)('A' + drive_index);
    const bool has_mscdex = MSCDEX_HasDrive(drv_letter);
    if (!has_atapi && !has_mscdex) return false;

    CDROM_Interface* empty_cd = NULL;
    const bool got_empty = (!CDROM_AllocateInterface("empty", true, 0xFFFF, &empty_cd) && empty_cd != NULL);

    if (has_atapi) {
        IDE_KioskRemoveMedia(atapi, got_empty ? empty_cd : NULL); // The device takes the reference
    }

    if (has_mscdex && got_empty) {
        const uint8_t subUnit = MSCDEX_GetSubUnit(drv_letter);
        MSCDEX_ReplaceDrive(empty_cd, subUnit);
        SyncEjectedCDROM(drive_index);
        if (!has_atapi) {
            empty_cd->Release();
        }
    } else if (!has_atapi && got_empty) {
        empty_cd->Release();
    }

    LOG_MSG("KIOSK IDE: Ejected ATAPI CD-ROM media on Drive %c:", drv_letter);
    return true;
}

bool KioskMediaBridge::GetATAPISense(unsigned char drive_index, uint8_t& out_sk, uint8_t& out_asc, uint8_t& out_ascq, int& out_loading_mode) {
    IDE_KioskATAPI atapi;
    if (!IDE_KioskFindATAPI(drive_index, /*create=*/false, atapi)) return false;
    IDE_KioskGetSense(atapi, out_sk, out_asc, out_ascq, out_loading_mode);
    return true;
}

imageDisk* KioskMediaBridge::FindMountedHardDisk(const std::string& host_path) {
    if (host_path.empty()) return NULL;
    const std::string want = StripWriteProtectPrefix(host_path);
    for (int i = 2; i < MAX_DISK_IMAGES; ++i) { // 0 and 1 are the floppy drives
        imageDisk* d = imageDiskList[i];
        if (d != NULL && d->hardDrive && PathsEqual(StripWriteProtectPrefix(d->diskname), want)) return d;
    }
    return NULL;
}

void KioskMediaBridge::DiscardEjectedMedia() {
    for (int drive = 0; drive < 2; ++drive) {
        EjectedFloppyShelf& shelf = shelves[drive];
        for (size_t i = 0; i < shelf.disks.size(); ++i) delete shelf.disks[i];
        for (size_t i = 0; i < shelf.swaps.size(); ++i) shelf.swaps[i]->Release();
        shelf = EjectedFloppyShelf();
    }
}

#endif // defined(C_KIOSK)
