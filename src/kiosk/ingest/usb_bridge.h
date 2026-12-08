#ifndef DOSBOX_KIOSK_USB_BRIDGE_H
#define DOSBOX_KIOSK_USB_BRIDGE_H

#include "../kiosk_types.h"
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class KioskDatabase;

struct UsbVolumeInfo {
    std::string mount_path;      // Normalized mount root (e.g. "E:\\" or "/run/media/kiosk/USB")
    std::string volume_label;    // Display label for UI & media_group ("USB: <label>")
    bool is_optical = false;     // True for CD/DVD drives
    int media_count = 0;         // Number of disk images indexed from this volume
    int archive_count = 0;       // Number of GOG/Steam archives discovered on this volume
    std::string documents_dir;   // Optional "<mount>/DOCUMENTS" or "<mount>/DOS_FILES" folder
};

struct UsbArchiveCandidate {
    std::string file_path;
    std::string mount_path;
    std::string display_name;
    bool is_gog_installer = false;
};

class KioskUsbBridge {
public:
    static KioskUsbBridge& GetInstance();

    // Initializes removable storage watching.
    // If watch_root is empty, uses platform defaults (/run/media/kiosk + /run/media/$USER on Linux;
    // Win32 GetLogicalDrives() on Windows).
    // Set enable_os_polling=false in headless unit tests to prevent host drive scans.
    bool Initialize(const std::string& watch_root = "", bool enable_os_polling = true);
    void Shutdown();
    bool IsInitialized() const { return m_initialized.load(); }

    // Non-blocking poll invoked periodically from Kiosk pre-boot & F12+D overlay loops. Scans run
    // on one persistent worker thread (started on first use, joined by Shutdown()).
    void PollEventsNonBlocking();
    void RescanNow();

    // Diagnostics (tests): blocks until no scan is running or queued, or the timeout elapses;
    // and how many times the worker thread has been started since process start.
    bool WaitForScanIdle(uint32_t timeout_ms) const;
    uint64_t GetScanWorkerStartCount() const { return m_scan_worker_starts.load(); }
    uint64_t GetScanPassCount() const { return m_scan_passes.load(); }
    // Test hook: runs on the worker at the start of every scan pass (empty to clear)
    void SetScanPassHookForTest(std::function<void()> hook);

    // Safely ejects any active DOSBox-X drives pointing into mount_path, purges removable
    // media_pool rows, and requests OS dismount/sync. On Linux, when the process may not unmount
    // (EPERM/EACCES: the appliance runs it as the unprivileged kiosk user), it writes the mount
    // path to the root eject helper's FIFO (kiosk-eject-helper.sh) and waits for the mount to go.
    bool SafeUnmountDevice(const std::string& mount_path);
    // Test hook (Linux): replaces umount2 (unmount_op returns 0 or an errno), the helper FIFO and
    // the wait. An empty fifo_path restores the defaults.
    void SetPrivilegedUnmountForTest(const std::string& fifo_path, uint32_t timeout_ms,
                                     std::function<int(const char*)> unmount_op);

    // Monotonic revision incremented on mount/unmount so UI drawers refresh lazily (zero per-frame SQLite)
    uint64_t GetChangeRevision() const { return m_change_revision.load(); }

    // Cached volume & archive accessors (thread-safe, zero SQLite)
    std::vector<UsbVolumeInfo> GetActiveVolumes() const;
    std::vector<UsbArchiveCandidate> GetDiscoveredArchives() const;
    std::string GetPreferredUsbDocumentsDir() const;

    // Deterministic entry points (also used directly by unit tests)
    bool OnVolumeMounted(const std::string& mount_path,
                         const std::string& explicit_label = "",
                         bool is_optical = false,
                         bool force_rescan = false);
    bool OnVolumeRemoved(const std::string& mount_path);

    // Pure classification & normalization helpers
    static bool IsSupportedDiskImageExtension(const std::string& filename);
    static bool IsImportableArchiveFilename(const std::string& filename, bool* out_is_gog = nullptr);
    static std::string NormalizeMountPath(const std::string& path);
    static bool PathStartsWithMount(const std::string& file_path, const std::string& mount_path);
    static std::string DeriveVolumeLabelFromPath(const std::string& mount_path);

    // Validates that a removable-USB media path resolves (after symlinks) inside an active removable root
    bool IsPathContainedInActiveRemovableMount(const std::string& file_path) const;

    // For MediaInspector: the same checks against the active volumes plus any volume that
    // OnVolumeMounted() is still scanning (its media is inspected before the volume is published).
    // The launch guard keeps the active-only check above.
    bool IsOnRemovableMountForInspection(const std::string& file_path) const;
    bool IsPathContainedInRemovableMountForInspection(const std::string& file_path) const;

private:
    friend class KioskCore; // Owns the instances (kiosk_core.h)
    explicit KioskUsbBridge(KioskDatabase& db); // Media records go to db
    ~KioskUsbBridge();
    KioskUsbBridge(const KioskUsbBridge&) = delete;
    KioskUsbBridge& operator=(const KioskUsbBridge&) = delete;

    void PollLinuxInotify();
    void PollWindowsLogicalDrives();
    void RefreshLinuxWatchRoots();
    void ScanExistingLinuxMounts();

    void ScanVolumeRecursive(const std::string& dir,
                             const std::string& mount_root,
                             const std::string& volume_label,
                             int depth,
                             int max_depth,
                             std::vector<MediaPoolRecord>& out_media_records,
                             std::vector<UsbArchiveCandidate>& out_archives,
                             std::string& out_docs_dir);
    void EjectActiveDrivesUnderMount(const std::string& mount_path);
    void DispatchAsyncPoll(bool rescan_existing);
    void ScanWorkerLoop();
    void RunScanPass(bool rescan_existing);
    void DrainPendingMainThreadActions();
    void JoinScanThread();
    std::vector<std::string> ActiveMountRoots() const;
    std::vector<std::string> InspectionMountRoots() const;  // Active plus m_scanning_mounts
    bool IsPathContainedInMounts(const std::string& file_path, const std::vector<std::string>& roots) const;
    // Resolves file_path to its final form (links followed) and reports whether it is a regular
    // file inside one of roots; does not look into CUE sheets
    bool ResolveFileInMounts(const std::string& file_path, const std::vector<std::string>& roots,
                             std::string& out_resolved) const;

    KioskDatabase& m_db;
    mutable std::mutex m_mutex;
    std::atomic<bool> m_initialized;
    std::atomic<uint64_t> m_change_revision;
    std::atomic<bool> m_os_polling_enabled;
    // Scan worker. m_scan_cv signals a queued pass or a stop; m_scan_idle_cv signals that the
    // worker went idle. A routine poll arriving during a pass is dropped; a forced rescan is queued.
    bool m_scan_running = false;            // Guarded by m_mutex: a pass is in progress
    bool m_scan_queued = false;             // Guarded by m_mutex: a pass is waiting to start
    bool m_pending_forced_rescan = false;   // Guarded by m_mutex: the next pass rescans volumes
    bool m_scan_stop = false;               // Guarded by m_mutex: the worker must exit
    std::atomic<bool> m_scan_cancel;        // Aborts an in-flight pass (shutdown)
    std::condition_variable m_scan_cv;
    mutable std::condition_variable m_scan_idle_cv;
    std::atomic<uint64_t> m_scan_worker_starts{0};
    std::atomic<uint64_t> m_scan_passes{0};
    std::function<void()> m_scan_pass_hook; // Guarded by m_mutex (tests only)
    // Guarded by m_mutex: the unprivileged eject path (SetPrivilegedUnmountForTest)
    std::string m_eject_fifo_path;
    uint32_t m_eject_timeout_ms = 0;
    std::function<int(const char*)> m_unmount_op;
    uint64_t m_removal_generation = 0;      // Guarded by m_mutex; bumped in OnVolumeRemoved()
    std::thread m_scan_thread;
    std::thread::id m_main_thread_id;
    uint32_t m_last_poll_ticks = 0;

    // Pending main-thread UI/emulation actions queued by the background worker
    std::vector<std::string> m_pending_eject_mounts;

    // Linux inotify state
    int m_inotify_fd = -1;
    std::vector<std::string> m_watch_roots;
    struct WatchEntry {
        int wd = -1;
        std::string root_path;
    };
    std::vector<WatchEntry> m_watch_descriptors;

    // Windows logical drive bitmask & per-letter volume serial state
    uint32_t m_last_drive_mask = 0;
    uint32_t m_drive_serials[26];

    std::vector<UsbVolumeInfo> m_active_volumes;
    std::vector<UsbArchiveCandidate> m_discovered_archives;
    // Guarded by m_mutex: roots OnVolumeMounted() is scanning, one entry per scan in flight
    std::vector<std::string> m_scanning_mounts;
};

#endif // DOSBOX_KIOSK_USB_BRIDGE_H
