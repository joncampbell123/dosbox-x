#ifndef DOSBOX_KIOSK_DB_H
#define DOSBOX_KIOSK_DB_H

#include "kiosk_types.h"
#include <string>
#include <vector>
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>

struct sqlite3;

// Why Open fell back to an in-memory database instead of the file it was given
enum class KioskDbFallback {
    NONE,           // The requested database is open (or ":memory:" was asked for)
    CANNOT_OPEN,    // The file could not be opened or created
    READ_ONLY,      // It needs migrating but cannot be written (a current read-only file opens)
    LOCKED,         // Another connection still held it after the busy timeout
    NEWER_VERSION,  // Its schema version is newer than this build knows; it is left untouched
    SCHEMA_FAILED,  // It could not be read or migrated (an I/O error)
    DAMAGED         // It is damaged and could not be moved aside and replaced (see KioskDbRecovery)
};

// What Open did about a damaged catalog file (a torn write after a power cut, a bad sector).
// A file database is checked with PRAGMA quick_check when it opens; a damaged one is moved
// aside as "<path>.damaged-<UTC time>" (with its -wal/-shm) and replaced by the last good
// backup (BackupPathFor), or by a new empty catalog when there is no good backup.
enum class KioskDbRecovery {
    NONE,             // Nothing was wrong (or nothing could be done: see KioskDbFallback::DAMAGED)
    RESTORED_BACKUP,  // Replaced by the backup taken at the last clean start
    RESET             // No good backup: a new empty catalog
};

struct KioskDbRecoveryNote {
    KioskDbRecovery kind = KioskDbRecovery::NONE;
    std::string damaged_copy;      // Where the damaged file was moved (empty: it had gone missing)
    std::string damaged_backup;    // Where a damaged backup was moved, if it was
    std::string leftover_sidecars; // Prefix of a missing file's -wal/-shm, moved aside, if any
};

class KioskDatabase {
public:
    static KioskDatabase& GetInstance();

    // The schema version this build writes (PRAGMA user_version). Files from before versioning
    // read 0 and are migrated on open; a file newer than this is never written to.
    static constexpr int kSchemaVersion = 3;
    // How long a statement waits for another connection's lock before failing. It applies to
    // every statement, not only Open: a write blocked by another program (a previous kiosk
    // process, the sqlite3 CLI) waits up to this long, holding this object's mutex, rather than
    // failing at once and losing the change.
    static constexpr int kBusyTimeoutMs = 5000;

    // Several calls on this database that land together or not at all.
    //
    // The object holds the database lock from construction until Commit() or destruction.
    // The connection is shared, so this is what keeps other threads out: their calls wait for
    // the transaction to end. They can never join it, and are never rolled back with it. Calls
    // made inside it on the same thread run as usual, including methods that open their own
    // transaction (they become savepoints within this one).
    //
    // Keep the body to database calls: no file or disk-image I/O, and no waiting on another
    // thread (it may be waiting for this lock). Lock order is KioskUsbBridge -> KioskDatabase
    // (the bridge writes media rows under its own mutex), so a body must never call into the
    // bridge. The UI thread waits on this lock for the body's length; keep it short.
    // A transaction opened inside another becomes a savepoint, and rolls back only its own
    // part. End them innermost first: an outer Commit() while an inner one is open is refused.
    // If SQLite rolls the whole transaction back after an error, IsActive() turns false and
    // every write on this database is refused until the transaction ends: Commit() (which then
    // returns false) or destruction. Once it has ended, a write is a new transaction of its own.
    class Transaction {
    public:
        explicit Transaction(KioskDatabase& db);
        ~Transaction(); // Rolls back unless Commit() succeeded
        // False if it could not begin (database closed, file locked past the busy timeout),
        // SQLite has already rolled it back after an error (a full disk, an I/O error), or an
        // inner level could not be undone (it can then only roll back)
        bool IsActive() const;
        // Makes its changes permanent. False if they could not be: they are rolled back. Either
        // way a transaction that began is over and its lock released. Refused (false, still
        // open) while an inner transaction is open; one that never began keeps the lock until
        // destruction.
        bool Commit();

    private:
        Transaction(const Transaction&) = delete;
        Transaction& operator=(const Transaction&) = delete;
        KioskDatabase& m_db;
        std::unique_lock<std::recursive_mutex> m_lock;
        int m_depth = 0;          // 1 for the outermost transaction; 0 if it did not begin
        uint64_t m_epoch = 0;     // The connection it began on (a Close or Open ends it)
        bool m_done = false;
    };

    // Opens db_path (":memory:" or empty for memory), creating or migrating its schema in one
    // transaction. A damaged file is replaced first (GetRecoveryNote). After a clean open of a
    // writable file, refreshes its backup (BackupPathFor). If the file cannot be used, opens
    // ":memory:" instead and records why (GetFallbackReason); returns false only if even that fails.
    bool Open(const std::string& db_path);
    static std::string BackupPathFor(const std::string& db_path) { return db_path + ".bak"; }
    KioskDbRecoveryNote GetRecoveryNote() const; // From the last Open
    void Close();
    bool IsOpen() const;
    // Open and not opened read-only (a current file opens read-only when it cannot be written).
    // Best effort: a read-only folder, a lock held past the busy timeout or a full disk still
    // read as writable. An in-memory fallback is writable too (see IsFallbackInMemory).
    bool IsWritable() const;
    std::string GetActiveDatabasePath() const;
    static std::string GetDefaultDatabasePath();
    int GetSchemaVersion() const; // 0 when closed
    // Random identity of this catalog, created with its schema (kiosk_meta, v2). Empty when
    // closed or unreadable. A Mode B journal names it, so only the catalog that published an
    // import can settle it (see KioskCatalogJournalOwnerState).
    std::string GetCatalogId() const;
    bool IsFallbackInMemory() const { return GetFallbackReason() != KioskDbFallback::NONE; }
    KioskDbFallback GetFallbackReason() const;
    static const char* DescribeFallback(KioskDbFallback reason); // Short user-facing phrase

    std::string GetSQLiteVersion() const;

    // Change notification without upward dependencies: every successful mutation (and every
    // Open/Close) bumps a monotonic generation. Consumers (UI caches, previews) poll it and
    // reload when it moves; the data layer never calls into them.
    uint64_t GetChangeGeneration() const { return m_change_generation.load(std::memory_order_acquire); }
    uint64_t GetConfigGeneration() const { return m_config_generation.load(std::memory_order_acquire); }

    // 1. Kiosk Configuration
    bool GetConfig(KioskConfigRecord& out_config);
    bool UpdateConfig(const KioskConfigRecord& config);

    // 2. Virtual Machines
    std::vector<MachineRecord> GetAllMachines();
    bool GetMachine(const std::string& id, MachineRecord& out_machine);
    bool InsertMachine(const MachineRecord& machine);
    bool InsertMachineWithBindings(const MachineRecord& machine, const std::vector<CaddyBindingRecord>& bindings);
    bool UpdateMachine(const MachineRecord& machine);
    bool DeleteMachine(const std::string& id);

    // 3. Carousel Catalog Items (Games & Applications)
    std::vector<CatalogItemRecord> GetAllCatalogItems();
    std::vector<CatalogItemRecord> GetItemsByType(const std::string& item_type);
    bool GetItem(const std::string& id, CatalogItemRecord& out_item);
    // Publication receipts (schema v3, kiosk_publications): the durable record of a Mode B
    // import's two-phase commit, keyed by its journal owner tag and independent of item and
    // machine rows. RecordPublicationIntent commits a PENDING receipt on its own, before the
    // disk commit is prepared; MarkPublicationPublished flips it inside the publishing
    // transaction. A catalog copy older than the import has no receipt at all.
    enum class PublicationState { NONE, PENDING, PUBLISHED };
    bool RecordPublicationIntent(const std::string& tag);
    bool MarkPublicationPublished(const std::string& tag);
    // Committed state only: fails (false) inside a transaction, or on any lookup error
    bool GetPublicationState(const std::string& tag, PublicationState& out_state);
    std::vector<CatalogItemRecord> GetItemsForMachine(const std::string& machine_id);
    bool GetItemsForMachine(const std::string& machine_id, std::vector<CatalogItemRecord>& out_items);
    bool InsertCatalogItem(const CatalogItemRecord& item);
    bool UpdateCatalogItem(const CatalogItemRecord& item);
    bool DeleteCatalogItem(const std::string& id);
    bool IncrementPlayCount(const std::string& id);

    // 4. Global Media Pool
    std::vector<MediaPoolRecord> GetAllMedia();
    bool GetMedia(const std::string& id, MediaPoolRecord& out_media);
    bool GetMediaByPath(const std::string& file_path, MediaPoolRecord& out_media);
    bool InsertMedia(const MediaPoolRecord& media);
    bool UpdateMedia(const MediaPoolRecord& media);
    bool DeleteMedia(const std::string& id);
    bool RenameMediaGroup(const std::string& old_group, const std::string& new_group);
    bool AssignMediaGroupBatch(const std::vector<std::string>& media_ids, const std::string& new_group);
    std::vector<MediaPoolRecord> GetRemovableUsbMedia();
    int DeleteRemovableUsbMediaByPrefix(const std::string& mount_prefix);
    int PurgeStaleRemovableUsbMedia();

    // 5. Session Caddy Bindings
    std::vector<CaddyBindingRecord> GetCaddyBindingsForMachine(const std::string& machine_id);
    std::vector<CaddyBindingRecord> GetCaddyBindingsForItem(const std::string& item_id);
    bool AddCaddyBinding(const CaddyBindingRecord& binding);
    bool DeleteCaddyBinding(int id);
    bool ClearCaddyBindingsForMachine(const std::string& machine_id);
    bool ClearCaddyBindingsForItem(const std::string& item_id);

    // 6. Pre-Staged Operating System Distributions
    std::vector<OSDistributionRecord> GetAllOSDistributions();
    bool GetOSDistribution(const std::string& id, OSDistributionRecord& out_os);
    bool InsertOSDistribution(const OSDistributionRecord& os);

    // 7. Software Signatures (Fingerprints)
    bool FindSoftwareSignature(const std::string& exec_filename, const std::string& header_crc32, SoftwareSignatureRecord& out_sig);
    bool InsertSoftwareSignature(const SoftwareSignatureRecord& sig);

private:
    friend class KioskCore; // Owns the instances (kiosk_core.h)
    KioskDatabase() = default;
    ~KioskDatabase();
    KioskDatabase(const KioskDatabase&) = delete;
    KioskDatabase& operator=(const KioskDatabase&) = delete;

    bool OpenInternal(const std::string& path);
    KioskDbFallback TryOpenInternal(const std::string& path);
    // Moves the damaged file at path aside and opens the backup or a new catalog in its place.
    // older_than_backup: the file is sound but older than its backup; the caller has recorded
    // the recovery and staged the backup (prestaged) while the file was still open.
    KioskDbFallback RecoverDamagedInternal(const std::string& path, bool older_than_backup,
                                           const std::string& prestaged = std::string());
    // kiosk_meta 'generation': bumped (committed) before every backup, so a catalog that falls
    // back to an older state (a lost WAL, an empty file) reads lower than its backup. -1 if unread.
    long long ReadGenerationInternal();
    // The catalog file is missing but its backup is there: puts a copy of the backup in place.
    // interrupted: an earlier recovery was cut short (its marker is there), so starting empty is
    // a reset to announce even if nothing else is left of the old catalog.
    KioskDbFallback RestoreMissingInternal(const std::string& path, bool interrupted);
    // Stages a self-contained snapshot of a usable backup. expected_id, when known, must match
    // the backup's catalog_id; another catalog's backup is set aside like a damaged one.
    KioskDbFallback StageBackupInternal(const std::string& path, const std::string& expected_id,
                                        std::string& out_staged, std::string& out_damaged_backup);
    void RefreshBackupInternal(const std::string& path);
    KioskDbFallback MigrateSchemaInternal();
    bool ReadUserVersionInternal(int& out_version);
    bool EnsureMediaGroupColumnInternal();
    bool SeedDefaultData();
    bool ExecuteSqlInternal(const char* sql);
    // Transactions that nest: the outermost is BEGIN IMMEDIATE, an inner one a SAVEPOINT.
    // BeginInternal returns the new depth (0 on failure); EndInternal commits or rolls back
    // that level and is a no-op if the connection it began on was closed meanwhile.
    int BeginInternal();
    bool EndInternal(int depth, uint64_t epoch, bool commit);
    bool InTransactionInternal() const;
    bool TxLostInternal() const; // Inside a level SQLite rolled back, or a poisoned one: writes refused
    void CloseInternal();
    void NotifyChanged(bool config_changed = false) {
        m_change_generation.fetch_add(1, std::memory_order_acq_rel);
        if (config_changed) m_config_generation.fetch_add(1, std::memory_order_acq_rel);
    }

    std::atomic<uint64_t> m_change_generation{1};
    std::atomic<uint64_t> m_config_generation{1};
    // Recursive so a Transaction can hold it while the calls inside it take it again
    mutable std::recursive_mutex m_mutex;
    sqlite3* m_db = nullptr;
    int m_tx_depth = 0;      // Open transaction levels (Transaction plus internal ones)
    uint64_t m_epoch = 0;    // Bumped by CloseInternal: a transaction never outlives its connection
    bool m_tx_poisoned = false;       // An inner level's ROLLBACK TO failed: the outer one must roll back
    bool m_tx_config_written = false; // UpdateConfig ran inside the open transaction
    std::string m_active_path;
    int m_schema_version = 0;
    std::string m_catalog_id;
    KioskDbFallback m_fallback = KioskDbFallback::NONE;
    KioskDbRecoveryNote m_recovery;
};

// Test hook: while set, a rename made to set a catalog backup aside (or to undo one) fails when
// the predicate returns true for its source path
void KioskDbSetBackupRenameFaultForTest(std::function<bool(const std::string& from)> fails);

#endif // DOSBOX_KIOSK_DB_H
