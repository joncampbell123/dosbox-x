#ifndef DOSBOX_KIOSK_HOST_H
#define DOSBOX_KIOSK_HOST_H

#include <string>
#include <cstdint>
#include <cstdio>

enum class KioskHostProfile {
    DESKTOP_BIG_PICTURE = 0,
    APPLIANCE_KMSDRM
};

class KioskHost {
public:
    // Deployment profile detection (Buildroot/KMSDRM appliance vs Desktop Big-Picture)
    static KioskHostProfile DetectHostProfile();
    static const char* GetHostProfileDisplayName(KioskHostProfile profile);

    // Cross-platform data root & standardized storage hierarchy
    // Appliance Linux: /var/lib/dosbox-kiosk
    // Desktop Windows: %LOCALAPPDATA%\DOSBox-Kiosk (fallback %APPDATA%, then .)
    // Desktop Linux/macOS: $XDG_DATA_HOME/dosbox-kiosk or $HOME/.local/share/dosbox-kiosk
    static std::string GetDataRootDir();
    static std::string GetConfigDir(const std::string& root_override = "");
    static std::string GetMediaPoolDir(const std::string& root_override = "");
    static std::string GetOSInstallersDir(const std::string& root_override = "");
    static std::string GetIngestStagingDir(const std::string& root_override = "");
    static std::string GetMachinesDir(const std::string& root_override = "");
    static std::string GetIconCacheDir(const std::string& root_override = "");

    static std::string GetDefaultDatabasePath(const std::string& root_override = "");
    static std::string GetDefaultBaseConfPath(const std::string& root_override = "");
    static std::string GetDefaultMapperPath(const std::string& root_override = "");
    // On the appliance (DOSBOX_KIOSK_APPLIANCE=1): why the data partition is not mounted, as
    // kiosk-data-prepare.sh recorded it in /run/kiosk-data-unavailable (path overridable with
    // DOSBOX_KIOSK_DATA_STATUS, for tests). Empty when it is mounted, or off the appliance.
    static std::string GetApplianceDataNotice();
    // On the appliance: kiosk-data-prepare.sh had to repair the data partition with e2fsck -fy
    // this boot (/run/kiosk-data-repaired, override DOSBOX_KIOSK_DATA_REPAIRED) and the user has
    // not been shown the notice yet. "Shown" is a marker in the session runtime directory (a
    // reboot clears it), created by MarkApplianceDataRepairAnnounced when the UI takes the notice.
    static bool IsApplianceDataRepairPending();
    // Claims the announcement (exclusive create); false if it was already claimed or could not be
    // recorded (then a later session announces it again)
    static bool MarkApplianceDataRepairAnnounced();
    static void ForgetApplianceDataRepairAnnouncement(); // Tests: forget the "once"

    // Ephemeral per-session files (dispatch floppy, synthesized session conf).
    // Windows: %TEMP% (fallback %TMP%, then the working directory), as UTF-8.
    // POSIX: $XDG_RUNTIME_DIR, else a private 0700 /tmp/dosbox-kiosk-<euid>-<pid> directory
    // (an existing one must be a real directory owned by us with no group/other access).
    // Under the shared $XDG_RUNTIME_DIR the file names carry the PID, so concurrent instances
    // never collide. Returns "" when no safe directory is available.
    static std::string GetSessionRuntimeDir();
    static std::string GetSessionDispatchImagePath();
    static std::string GetSessionConfPath();
    // Removes the private /tmp session directory once it is empty (no-op otherwise)
    static void RemoveSessionRuntimeDirIfEmpty();

    // Ensures all standard Kiosk subdirectories exist on disk
    static bool EnsureDataDirectories(const std::string& root_override = "");
    static bool EnsureDirectoryRecursive(const std::string& dir_path);
    static bool FileExists(const std::string& file_path);
    // Returns true ONLY when the OS confirms the path does not exist (returns false on EACCES / permission errors)
    static bool IsFileConfirmedMissing(const std::string& file_path);
    // A regular file of 0 bytes, from its metadata only (never opens it: a FIFO would block).
    // False for anything else, including a path that cannot be examined.
    static bool IsEmptyRegularFile(const std::string& file_path);
    static std::string JoinPath(const std::string& base, const std::string& child);

    // Host file access for the UTF-8 paths the kiosk uses everywhere (the data root under a
    // user profile with non-ASCII letters). On Windows these use the wide APIs: the narrow CRT
    // and *A calls read the ANSI code page and would open a different, mangled path.
    static std::FILE* OpenFile(const std::string& path, const char* mode);
    static bool RemoveFile(const std::string& path);
    static bool RenameFile(const std::string& from, const std::string& to); // As std::rename
    static bool MoveFileReplacing(const std::string& from, const std::string& to); // Overwrites "to"
    // Creates path for binary writing, failing (errno EEXIST) if it already exists
    static std::FILE* CreateNewFile(const std::string& path);
#if defined(_WIN32)
    static std::wstring ToWide(const std::string& utf8_path); // Invalid bytes become U+FFFD
#endif
    static bool ReadFileToString(const std::string& path, std::string& out, size_t max_bytes = 64u << 20);
    static bool WriteStringToFile(const std::string& path, const std::string& data);

    // The form of an existing host path that DOSBox-X's own file code can open. DOSBox-X reads
    // host paths in MOUNT/IMGMOUNT and its config files through the ANSI code page or the DOS
    // code page, never UTF-8, so on Windows a non-ASCII path becomes its 8.3 short form (all
    // ASCII). ASCII paths, paths that do not exist yet, volumes without short names and other
    // platforms return the path unchanged.
    static std::string GetEmulatorPath(const std::string& path);

    // Strips trailing separators (keeps "/" and Windows drive roots such as "E:\\").
    static std::string NormalizeDirPath(const std::string& path);
    // True when file_path equals dir_path or lies beneath it (separator-aware; on Windows
    // case-insensitive and '/' == '\\'). Used for USB mount containment checks.
    static bool PathIsWithin(const std::string& file_path, const std::string& dir_path);

    // Optional systemd sd_notify() supervision (no-op unless HAVE_LIBSYSTEMD is defined)
    static bool IsSystemdSupportCompiled();
    static void NotifySystemdReady();
    static void NotifySystemdStopping();
    static void PingSystemdWatchdog(uint32_t min_interval_ms = 5000);

private:
    // "Data partition repair announced this boot", in the session runtime directory (empty if none)
    static std::string ApplianceDataRepairMarker();
};

#endif // DOSBOX_KIOSK_HOST_H
