#ifndef DOSBOX_KIOSK_MEDIA_BRIDGE_H
#define DOSBOX_KIOSK_MEDIA_BRIDGE_H

#include <cstdint>
#include <string>
#include <vector>

class imageDisk;

// The kiosk's runtime media manager: hot-swaps, ejects and write-protects guest floppies (A:, B:)
// and CD-ROMs (D:, E:, ...) while a session runs, keeping both views of a drive in step: the
// integrated-DOS one (Drives[], DriveManager's swap chain, MSCDEX) and the hardware one
// (imageDiskList[], diskSwap[], the FDC, the ATAPI device). Main (emulation) thread only.
//
// It reaches DriveManager's private swap chain as a friend (src/dos/drives.h) and the IDE device
// through the IDE_Kiosk* hooks (include/ide.h), so the policy stays out of upstream files.
class KioskMediaBridge {
public:
    // Inserts host_path (in the form DOSBox-X opens, KioskHost::GetEmulatorPath) into drive,
    // reusing the slot of an image the drive has held this session.
    static bool AppendAndSwapDisk(int drive, const std::string& host_path, bool is_cdrom, bool write_protected = false);
    // Empties the drive. An ejected floppy's images are shelved, not deleted (open DOS files
    // still point at them): upstream's swap actions see an empty drive, and re-inserting an
    // image reuses it.
    static bool EjectDriveMedia(int drive, bool is_cdrom);
    // Logical write protection; refused (false) for an image the host opened read-only
    static bool SetFloppyWriteProtect(int drive, bool write_protected);

    // What the drive holds this session (shelved images included), for the overlay's caddy
    static int GetSlotCount(int drive);
    static int GetCurrentSlot(int drive);
    static std::vector<std::string> GetDrivePaths(int drive);
    // The inserted image's host path; "" when the drive is empty or ejected
    static std::string GetActiveDiskPath(int drive);

    // The ATAPI device behind a CD-ROM drive letter (created on the secondary IDE channel when
    // missing). A tray delay of 0 makes the disc ready at once with UNIT ATTENTION.
    static bool MountATAPIMedia(unsigned char drive_index, const char* host_path, double tray_delay_ms = 250.0);
    static bool NotifyATAPIMediaChange(unsigned char drive_index, double tray_delay_ms = 250.0);
    static bool EjectATAPIMedia(unsigned char drive_index);
    // Read-only: false when no ATAPI device serves the drive
    static bool GetATAPISense(unsigned char drive_index, uint8_t& out_sk, uint8_t& out_asc, uint8_t& out_ascq, int& out_loading_mode);

    // Frees the shelved images of ejected floppies. Only when no DOS file can still point at
    // them: on an in-session reboot of a booted guest (the DOS kernel shut down at BOOT), and in
    // tests. Otherwise a session's shelf lives until the session process exits (each session
    // ends in a re-exec).
    static void DiscardEjectedMedia();

    // The hard disk DOSBox-X has mounted from host_path (any BIOS disk slot), or NULL. Reading a
    // mounted image through it sees the guest's writes, and works while DOSBox-X holds the file
    // without sharing (Windows lockmount). Paths compare as the bridge's others do.
    static imageDisk* FindMountedHardDisk(const std::string& host_path);
};

#endif // DOSBOX_KIOSK_MEDIA_BRIDGE_H
