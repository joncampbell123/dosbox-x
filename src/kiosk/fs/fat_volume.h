#ifndef DOSBOX_KIOSK_FAT_VOLUME_H
#define DOSBOX_KIOSK_FAT_VOLUME_H

// Shared FAT12/FAT16/FAT32 layer for every kiosk consumer that reads or mutates a guest
// disk image (boot injector AUTOEXEC hook, Mode B archive injection, image crawler).
//
// Crash safety: a writable volume never overwrites live metadata in place.
//  * New file/directory data is written straight into clusters that were free when the
//    volume was mounted; nothing on disk references them until the commit lands.
//  * Every other sector (FAT copies, directory sectors, FSInfo, rewritten file data) is
//    staged in memory and applied by KioskSectorDevice::CommitSectorsAtomically(). File
//    devices first write the original sectors to an fsync'd "<image>.kiosk-journal" undo
//    log, apply the new sectors, then delete the log. Opening an image with a leftover
//    log rolls it back, so the image is always either fully old or fully new.
//
// Two-phase commit (Mode B import): PrepareCommit() writes the journal and applies the
// sectors but leaves the journal valid, so the image still rolls back after a crash.
// FinalizeCommit() is the commit point; AbortPreparedCommit() rolls back. A prepared commit
// carries an owner tag (e.g. "catalog_item:<id>"). If the process dies between the owner's
// own commit (the catalog row) and FinalizeCommit(), recovery asks the registered owner
// resolver whether the owner committed: if it did, the journal is discarded (rolled forward).

#include "../kiosk_types.h"
#include <cstdint>
#include <cstdio>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <shared_mutex>
#include <string>
#include <vector>

#if defined(C_KIOSK)

class imageDisk;

// Replaces a host file via "<path>.kiosk-tmp" + fsync + rename, so a crash leaves either
// the old or the new contents, never a truncated file.
bool KioskWriteHostFileAtomically(const std::string& path, const std::string& contents);
// fsyncs the directory containing `path` so a rename/create in it is durable (POSIX).
bool KioskSyncHostDirectoryOf(const std::string& path);
// fsyncs the existing file `from`, renames it over `to` and fsyncs the directory, so a crash
// leaves either the old `to` or the complete new one. False if any step failed.
bool KioskReplaceHostFileDurably(const std::string& from, const std::string& to);
// Test hook: the next directory sync reports failure (after syncs_to_let_through succeed).
void KioskSetDirectorySyncFaultInjection(bool fail_next_sync, int syncs_to_let_through = 0);

// Directory entry as reported by KioskFatVolume (and FatReadOnlyVfs)
struct FatDirEntry {
    std::string name;         // Reconstructed VFAT LFN (UTF-8) or 8.3 short name
    std::string short_name;   // Canonical 8.3 short name (uppercase)
    bool is_directory = false;
    uint8_t attributes = 0;
    uint32_t first_cluster = 0;
    uint32_t file_size = 0;
    uint64_t entry_lba = 0;      // Sector holding the 32-byte short-name entry
    uint32_t entry_offset = 0;   // Byte offset of that entry inside the sector
};

// ----------------------------------------------------------------------------
// Sector devices (512-byte sectors only)
// ----------------------------------------------------------------------------
class KioskSectorDevice {
public:
    typedef std::map<uint64_t, std::vector<uint8_t>> SectorMap;

    virtual ~KioskSectorDevice() {}
    virtual uint64_t GetSectorCount() const = 0;
    virtual bool IsWritable() const = 0;
    virtual bool ReadSectors(uint64_t lba, uint32_t count, uint8_t* out) = 0;
    // Unjournaled write. Only for sectors that no committed metadata references yet.
    virtual bool WriteSectorsDirect(uint64_t lba, uint32_t count, const uint8_t* in) = 0;
    // Durably replaces every sector in the map, all-or-nothing across crashes.
    virtual bool CommitSectorsAtomically(const SectorMap& sectors) = 0;
    // Called after a failed commit (or an abandoned prepared one); the device must not be
    // written through again. The default drops a prepared-but-unapplied commit.
    virtual void AbandonAfterFailedCommit() {
        m_default_prepared.clear();
        m_default_has_prepared = false;
    }

    // Two-phase form of CommitSectorsAtomically. After a successful Prepare the device holds
    // the change until FinalizePrepared() (the commit point) or AbortPrepared() (roll back).
    // This default keeps the sectors and applies them at Finalize; file devices override it
    // so the change is durable, and crash-recoverable, from Prepare on.
    virtual bool PrepareSectorsAtomically(const SectorMap& sectors, const std::string& owner_tag);
    virtual bool FinalizePrepared();
    virtual bool AbortPrepared();

private:
    SectorMap m_default_prepared;
    bool m_default_has_prepared = false;
};

// Answer of the journal owner resolver (see SetJournalOwnerResolver)
enum class KioskJournalOwnerState { COMMITTED, NOT_COMMITTED, UNKNOWN };

class KioskFileSectorDevice : public KioskSectorDevice {
public:
    KioskFileSectorDevice() = default;
    ~KioskFileSectorDevice() override;
    KioskFileSectorDevice(const KioskFileSectorDevice&) = delete;
    KioskFileSectorDevice& operator=(const KioskFileSectorDevice&) = delete;

    // Holds a per-image lock until Close(): shared for read-only, exclusive for writable. The
    // lock spans processes (an OS file lock next to the in-process one), so another kiosk
    // process cannot write, recover or boot the image meanwhile; the guest pin and journal
    // recovery take it too.
    // Writable opens roll back an interrupted commit first; read-only opens never write
    // and fail while a journal is pending.
    bool Open(const std::string& path, bool writable, std::string* out_error = nullptr);
    void Close();

    uint64_t GetSectorCount() const override { return m_sector_count; }
    bool IsWritable() const override { return m_writable && !m_failed; }
    bool ReadSectors(uint64_t lba, uint32_t count, uint8_t* out) override;
    bool WriteSectorsDirect(uint64_t lba, uint32_t count, const uint8_t* in) override;
    bool CommitSectorsAtomically(const SectorMap& sectors) override;
    void AbandonAfterFailedCommit() override;
    // Prepare: journal (tagged with owner_tag, may be empty) + apply + fsync; the journal stays
    // valid. Finalize: the commit point. If Finalize fails on a tagged commit the journal is
    // made valid again but NOT rolled back: the owner may already have committed, so recovery
    // asks the resolver. Abort: roll back now (or at the next open if that fails).
    bool PrepareSectorsAtomically(const SectorMap& sectors, const std::string& owner_tag) override;
    bool FinalizePrepared() override;
    bool AbortPrepared() override;

    // Recovery of a journal whose owner tag is set asks this resolver (called with the image's
    // exclusive lock held: lock order image -> catalog database). COMMITTED discards the
    // journal and keeps the new contents; NOT_COMMITTED rolls back; UNKNOWN, or no resolver,
    // keeps the journal and reports the image as not recoverable yet. Untagged journals always
    // roll back. Pass an empty function to clear.
    static void SetJournalOwnerResolver(std::function<KioskJournalOwnerState(const std::string&)> resolver);

    // Journal of the canonical image path (symlinks resolved / full path), shared with the lock
    static std::string JournalPathFor(const std::string& image_path);
    static bool HasPendingJournal(const std::string& image_path);
    // Rolls back an interrupted commit and deletes the journal. A torn journal is discarded
    // (the image is only touched after the journal is durable). A journal that does not
    // match the image (size changed, or a sector holds neither the original nor the
    // journaled new contents) is moved to ".bad" and never applied.
    // Returns false when the image is busy (lock not acquired) or rollback failed.
    static bool RecoverPendingJournal(const std::string& image_path, bool* out_rolled_back = nullptr,
                                      bool wait_for_lock = true);
    // Call after creating or replacing an image file: a leftover journal belongs to the old one.
    static void QuarantinePendingJournal(const std::string& image_path);

    // Holds a shared lock on the image while DOSBox-X has it mounted for a guest session, so
    // no kiosk writer (e.g. a background Mode B import) can modify it underneath the guest.
    // Non-blocking: returns false if a writer currently holds the image. Replaces any
    // previous pin; released by ReleaseGuestSessionPin() or process exit/re-exec.
    static bool PinForGuestSession(const std::string& image_path);
    static void ReleaseGuestSessionPin();
    // True while image_path is the guest-pinned image. Readers (the software scan) check it
    // because their shared lock does not exclude the pin's shared lock.
    static bool IsPinnedForGuestSession(const std::string& image_path);
    // True when both paths name the same image (the identity its lock and journal use:
    // resolved absolute path, case-folded on Windows). Empty paths never match.
    static bool IsSameImage(const std::string& a, const std::string& b);

    // Test hook: when >= 0, the next commit stops after the journal is durable and this
    // many sectors were applied. simulate_power_cut leaves the journal as a dead process
    // would; otherwise it behaves like an I/O error (immediate rollback). Fires once.
    static void SetCommitFaultInjection(int sectors_applied_before_abort, bool simulate_power_cut = true);
    // Test hook: the next commit fails to invalidate its journal (the durable commit point).
    static void SetCommitInvalidateFault(bool fail_next_invalidation);
    // Test hook: after a failed commit point, "lose power" after this many rollback writes.
    static void SetRollbackFaultInjection(int writes_before_power_cut);

private:
    // Rewrites the journal whole (a valid undo record again), then restores every original
    // sector. False if either step failed; the journal is then left for recovery.
    bool RestoreJournalAndRollBack(const std::vector<uint8_t>& journal);

    std::FILE* m_file = nullptr;
    std::string m_path;
    uint64_t m_sector_count = 0;
    uint64_t m_file_bytes = 0;
    bool m_writable = false;
    bool m_failed = false;
    bool m_prepared = false;               // A prepared commit awaits Finalize/Abort
    std::string m_prepared_tag;
    std::vector<uint8_t> m_prepared_journal; // Empty when the prepared commit has no sectors
    bool m_lock_exclusive = false;
    std::shared_ptr<std::shared_timed_mutex> m_image_mutex;
    std::shared_ptr<void> m_os_lock; // Cross-process half of the image lock (fat_volume.cpp)
};

// Read-only (or writable) view over an in-memory raw image
class KioskMemorySectorDevice : public KioskSectorDevice {
public:
    // Read-only unless writable access is requested explicitly (never inferred from constness)
    explicit KioskMemorySectorDevice(const std::vector<uint8_t>& image) : m_ro(&image) {}
    enum WritableTag { kWritable };
    KioskMemorySectorDevice(std::vector<uint8_t>& image, WritableTag) : m_ro(&image), m_rw(&image) {}

    uint64_t GetSectorCount() const override { return m_ro->size() / 512U; }
    bool IsWritable() const override { return m_rw != nullptr; }
    bool ReadSectors(uint64_t lba, uint32_t count, uint8_t* out) override;
    bool WriteSectorsDirect(uint64_t lba, uint32_t count, const uint8_t* in) override;
    bool CommitSectorsAtomically(const SectorMap& sectors) override;

private:
    const std::vector<uint8_t>* m_ro = nullptr;
    std::vector<uint8_t>* m_rw = nullptr;
};

// Read-only adapter over a DOSBox-X imageDisk (VHD and other container formats)
class KioskImageDiskSectorDevice : public KioskSectorDevice {
public:
    KioskImageDiskSectorDevice(imageDisk* disk, bool owns_disk);
    ~KioskImageDiskSectorDevice() override;
    KioskImageDiskSectorDevice(const KioskImageDiskSectorDevice&) = delete;
    KioskImageDiskSectorDevice& operator=(const KioskImageDiskSectorDevice&) = delete;

    bool IsUsable() const;
    uint64_t GetSectorCount() const override;
    bool IsWritable() const override { return false; }
    bool ReadSectors(uint64_t lba, uint32_t count, uint8_t* out) override;
    bool WriteSectorsDirect(uint64_t, uint32_t, const uint8_t*) override { return false; }
    bool CommitSectorsAtomically(const SectorMap&) override { return false; }

private:
    imageDisk* m_disk = nullptr;
    bool m_owns = false;
};

// ----------------------------------------------------------------------------
// FAT volume
// ----------------------------------------------------------------------------
class KioskFatVolume {
public:
    // Directory handle for write APIs: 0 is always the root directory (all FAT types).
    static const uint32_t kRootDir = 0;

    KioskFatVolume() = default;
    ~KioskFatVolume();  // Discards uncommitted changes
    KioskFatVolume(const KioskFatVolume&) = delete;
    KioskFatVolume& operator=(const KioskFatVolume&) = delete;

    // The single partition-selection rule shared by every kiosk FAT consumer:
    //  1. LBA 0 holds a valid FAT boot sector -> superfloppy volume at LBA 0.
    //  2. Otherwise MBR entries with a FAT partition type (status 0x00/0x80), active
    //     entries first, then table order; the first whose boot sector validates wins.
    // A FAT-typed entry whose boot sector looks like FAT but fails validation rejects
    // the disk instead of falling through to a different volume.
    static bool SelectPartition(KioskSectorDevice& device, bool require_within_device,
                                uint32_t& out_lba, uint32_t& out_sector_count);

    // Mounts the selected partition of a caller-owned device. Writable mounts require
    // a writable device and a partition that lies entirely inside it.
    bool Mount(KioskSectorDevice* device, std::string* out_error = nullptr);
    // Opens an image file and owns the device. ".VHD" opens read-only via imageDisk.
    bool OpenImageFile(const std::string& path, bool writable, std::string* out_error = nullptr);
    // Mounts a caller-owned imageDisk read-only.
    bool OpenImageDisk(imageDisk* non_owning_disk, std::string* out_error = nullptr);
    void Close();  // Discards uncommitted changes

    bool IsMounted() const { return m_mounted; }
    // False while a commit is prepared: no writes until it is finalized or aborted
    bool IsWritable() const { return m_mounted && m_writable && !m_commit_prepared; }
    FilesystemType GetFilesystemType() const { return m_fs_type; }
    uint32_t GetPartitionLbaStart() const { return m_part_lba; }
    uint32_t GetBytesPerSector() const { return 512U; }
    uint32_t GetSectorsPerCluster() const { return m_sectors_per_cluster; }
    uint32_t GetClusterCount() const { return m_cluster_count; }

    // ---- Reading (sees staged changes) ----
    bool ListDirectory(const FatDirEntry* dir, std::vector<FatDirEntry>& out_entries) const;
    bool ListDirectoryCluster(uint32_t dir_cluster, std::vector<FatDirEntry>& out_entries) const;
    // Case-insensitive lookup by LFN or 8.3 name; accepts an optional "C:" prefix only.
    bool FindPath(const std::string& guest_path, FatDirEntry& out_entry) const;
    bool PathExists(const std::string& guest_path) const;
    bool ReadFile(const FatDirEntry& entry, std::vector<uint8_t>& out_data,
                  size_t max_bytes = 16U * 1024U * 1024U) const;

    // ---- Writing (staged until Commit) ----
    // Contract: if any write call fails, the caller must discard (DiscardChanges() or let the
    // volume go out of scope) rather than Commit(): a failed call may leave partial staging.
    // A failed Commit() unmounts the volume; reopen the image to continue.
    uint64_t ComputeFreeBytes() const;
    bool EnsureDirectoryPath(const std::string& guest_path, bool allow_lfn,
                             uint32_t& out_dir_cluster, std::string& out_error);
    bool EnsureChildDirectory(uint32_t parent_dir, const std::string& name, bool allow_lfn,
                              uint32_t& out_child_dir, std::string& out_error);
    // Creates a new file; fails if a file or directory of that name already exists.
    // (Not named CreateFile: that is a Win32 macro and would rename the symbol per-TU.)
    bool AddFile(uint32_t parent_dir, const std::string& name, const std::vector<uint8_t>& data,
                 bool allow_lfn, std::string& out_error);
    // Same, streaming a host file (UTF-8 path) one cluster at a time: memory use is one
    // cluster whatever the file size. Files of 4 GB or more are refused (FAT limit).
    bool AddFileFromHost(uint32_t parent_dir, const std::string& name, const std::string& host_path,
                         bool allow_lfn, std::string& out_error);
    // Rewrites an existing file's contents in place (reusing its cluster chain) or creates it.
    bool WriteFileReplacing(uint32_t parent_dir, const std::string& name, const std::vector<uint8_t>& data,
                            std::string& out_error);

    bool HasPendingChanges() const { return !m_dirty.empty(); }
    bool Commit(std::string* out_error = nullptr);
    void DiscardChanges();

    // Two-phase commit (see the top of this file). After PrepareCommit() no other write call
    // is accepted; FinalizeCommit() or AbortPreparedCommit() ends it, and Close() or the
    // destructor aborts it. A failed Prepare or Abort unmounts the volume, as a failed Commit
    // does; so does Abort itself (the staged state no longer matches the disk).
    // FinalizeCommit() failing on a tagged commit means "committed, recovery pending": the
    // image is left for the owner resolver to roll forward.
    bool PrepareCommit(const std::string& owner_tag, std::string* out_error = nullptr);
    bool FinalizeCommit(std::string* out_error = nullptr);
    bool AbortPreparedCommit();
    // Unmounts without finalizing or aborting: a file device keeps its valid journal, which the
    // next open or recovery settles through the owner resolver. For an owner whose own commit
    // may or may not have happened (Close() would roll back an item that was published).
    void AbandonPreparedCommit();
    bool HasPreparedCommit() const { return m_commit_prepared; }

private:
    bool ParseBootSector(uint32_t part_lba, uint32_t max_part_sectors, bool require_within_device);
    bool MountInternal(KioskSectorDevice* device, bool writable, std::string* out_error);

    bool ReadSector(uint64_t lba, uint8_t out[512]) const;
    bool StageSector(uint64_t lba, const uint8_t in[512]);
    bool IsFatSector(uint64_t lba) const;
    // Zero-copy view of a FAT sector (staged or cached); valid until the next peek.
    const uint8_t* PeekFatSector(uint64_t lba) const;

    uint64_t ClusterToLba(uint32_t cluster) const;
    bool IsValidCluster(uint32_t cluster) const;
    bool IsEndOfChain(uint32_t value) const;
    uint32_t EndOfChainValue() const;
    uint32_t ResolveDirCluster(uint32_t dir_handle) const;
    bool GetFatEntry(uint32_t cluster, uint32_t& out_value) const;
    bool SetFatEntry(uint32_t cluster, uint32_t value);
    bool AllocateChain(uint32_t count, std::vector<uint32_t>& out_chain);
    bool FreeChain(const std::vector<uint32_t>& chain);
    bool CollectChain(uint32_t first_cluster, std::vector<uint32_t>& out_chain) const;
    bool WriteClusterData(uint32_t cluster, const uint8_t* data);

    bool GetDirectorySectors(uint32_t dir_handle, std::vector<uint64_t>& out_lbas,
                             uint32_t& out_last_cluster) const;
    bool ParseDirectorySectors(const std::vector<uint64_t>& lbas, std::vector<FatDirEntry>& out_entries) const;
    bool FindInDirectory(uint32_t dir_handle, const std::string& name, FatDirEntry& out_entry) const;
    bool ShortNameExists(const std::vector<uint64_t>& lbas, const uint8_t sfn[11]) const;
    bool AddDirectoryEntry(uint32_t dir_handle, const std::string& name, uint8_t attr,
                           uint32_t first_cluster, uint32_t file_size, bool allow_lfn, std::string& out_error);
    bool CreateSubdirectory(uint32_t parent_dir, const std::string& name, bool allow_lfn,
                            uint32_t& out_cluster, std::string& out_error);
    bool StageFsInfoUpdate();
    void UnmountAfterFailedCommit();
    // Fills `len` bytes at file offset `off` (called in order, one cluster at a time)
    typedef std::function<bool(uint8_t* out, uint64_t off, size_t len)> ChunkReader;
    bool AddFileFromReader(uint32_t parent_dir, const std::string& name, uint64_t size,
                           const ChunkReader& read_chunk, bool allow_lfn, std::string& out_error);

    std::unique_ptr<KioskSectorDevice> m_owned_device;
    KioskSectorDevice* m_device = nullptr;
    bool m_mounted = false;
    bool m_writable = false;

    FilesystemType m_fs_type = FilesystemType::FAT16;
    uint32_t m_part_lba = 0;
    uint32_t m_sectors_per_cluster = 1;
    uint32_t m_reserved_sectors = 1;
    uint32_t m_num_fats = 2;
    uint32_t m_total_sectors = 0;
    uint32_t m_fat_size_sectors = 0;
    uint32_t m_root_dir_sectors = 0;
    uint32_t m_first_data_sector = 0;
    uint32_t m_cluster_count = 0;      // Usable clusters (limited by FAT capacity)
    uint32_t m_alloc_limit = 0;        // Allocatable clusters (limited to the image file size)
    uint32_t m_root_cluster = 0;       // FAT32 only
    uint32_t m_active_fat = 0;
    bool m_fat_mirroring = true;
    uint32_t m_fsinfo_sector = 0;      // FAT32 only, relative to partition (0 = none)

    // Transaction state
    std::map<uint64_t, std::vector<uint8_t>> m_dirty;            // Staged sectors
    mutable std::map<uint64_t, std::vector<uint8_t>> m_fat_cache; // Clean FAT sectors
    std::set<uint32_t> m_fresh_clusters;   // Free at mount, allocated since: written directly
    std::set<uint32_t> m_freed_clusters;   // Freed since mount: never reused before commit
    int64_t m_free_cluster_delta = 0;
    bool m_poisoned = false;            // A FAT update half-staged: only DiscardChanges() is safe
    bool m_commit_prepared = false;     // PrepareCommit() succeeded; Finalize/Abort pending
    uint32_t m_alloc_hint = 2;
};

#endif // defined(C_KIOSK)

#endif // DOSBOX_KIOSK_FAT_VOLUME_H
