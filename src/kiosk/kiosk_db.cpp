#include "config.h"

#if defined(C_KIOSK)

#include "kiosk_db.h"
#include "kiosk_host.h"
#include "fs/fat_volume.h"
#include "sqlite3.h"
#include "logging.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <ctime>
#include <random>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <direct.h>
#include <cwchar>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace {

// Helper to bind nullable std::string
void BindTextOrNull(sqlite3_stmt* stmt, int index, const std::string& val) {
    if (val.empty()) {
        sqlite3_bind_null(stmt, index);
    } else {
        sqlite3_bind_text(stmt, index, val.c_str(), -1, SQLITE_TRANSIENT);
    }
}

// Helper to read string from column safely
std::string ColumnTextSafe(sqlite3_stmt* stmt, int col) {
    const unsigned char* text = sqlite3_column_text(stmt, col);
    return text ? reinterpret_cast<const char*>(text) : "";
}

// The CHECK constraints keep these columns valid; an unknown value can only come from a
// hand-edited database, and falls back to the column default.
BootMode ColumnBootMode(sqlite3_stmt* stmt, int col) {
    const std::string name = ColumnTextSafe(stmt, col);
    BootMode mode = BootMode::INTEGRATED_DOS;
    if (!BootModeFromString(name, mode)) {
        LOG_MSG("KIOSK: Unknown boot_mode '%s' in database; using INTEGRATED_DOS", name.c_str());
    }
    return mode;
}

LaunchMechanism ColumnLaunchMechanism(sqlite3_stmt* stmt, int col) {
    const std::string name = ColumnTextSafe(stmt, col);
    LaunchMechanism mechanism = LaunchMechanism::INTEGRATED_AUTOEXEC;
    if (!LaunchMechanismFromString(name, mechanism)) {
        LOG_MSG("KIOSK: Unknown launch_mechanism '%s' in database; using INTEGRATED_AUTOEXEC", name.c_str());
    }
    return mechanism;
}

} // anonymous namespace

KioskDatabase::~KioskDatabase() {
    Close();
}

bool KioskDatabase::ExecuteSqlInternal(const char* sql) {
    if (!m_db) return false;
    char* err_msg = nullptr;
    int rc = sqlite3_exec(m_db, sql, nullptr, nullptr, &err_msg);
    if (rc != SQLITE_OK) {
        LOG_MSG("KIOSK: SQL error (%d): %s", rc, err_msg ? err_msg : "unknown");
        if (err_msg) sqlite3_free(err_msg);
        return false;
    }
    return true;
}

bool KioskDatabase::InTransactionInternal() const {
    return m_db != nullptr && sqlite3_get_autocommit(m_db) == 0;
}

bool KioskDatabase::TxLostInternal() const {
    // A level is still open here, but SQLite has rolled the transaction back (a full disk, an
    // I/O error, a RAISE(ROLLBACK)). A write now would commit on its own, outside the
    // transaction its caller is in, and survive the caller's failure path. Refused until the
    // level ends; reads still run.
    if (m_tx_depth > 0 && !InTransactionInternal()) {
        LOG_MSG("KIOSK: Database write refused: the enclosing transaction was rolled back");
        return true;
    }
    if (m_tx_depth > 0 && m_tx_poisoned) {
        LOG_MSG("KIOSK: Database write refused: the enclosing transaction can only roll back");
        return true;
    }
    return false;
}

int KioskDatabase::BeginInternal() {
    if (!m_db) return 0;
    if (m_tx_depth > 0 && !InTransactionInternal()) {
        // SQLite rolled the outer transaction back after an error: its savepoints are gone, and
        // a new level would run outside it. Refuse until the outer one ends.
        return 0;
    }
    if (m_tx_depth == 0) {
        // IMMEDIATE takes the write lock now, inside the busy timeout, rather than failing
        // with SQLITE_BUSY on the first write
        if (!ExecuteSqlInternal("BEGIN IMMEDIATE;")) return 0;
        m_tx_poisoned = false;
        m_tx_config_written = false;
    } else {
        if (m_tx_poisoned) return 0; // The transaction can only roll back now
        const std::string sp = "SAVEPOINT kiosk_tx_" + std::to_string(m_tx_depth + 1) + ";";
        if (!ExecuteSqlInternal(sp.c_str())) return 0;
    }
    return ++m_tx_depth;
}

bool KioskDatabase::EndInternal(int depth, uint64_t epoch, bool commit) {
    if (depth <= 0 || epoch != m_epoch) return false; // Its connection was closed: nothing to end
    if (depth != m_tx_depth) {
        // Ending an outer level while an inner one is still open: refused, so the caller can
        // still end it once the inner one is gone (Transaction keeps it pending)
        LOG_MSG("KIOSK: Transaction level %d ended while level %d is still open; ignored", depth, m_tx_depth);
        return false;
    }
    --m_tx_depth;
    if (!InTransactionInternal()) {
        // SQLite already rolled the whole transaction back (a full disk, an I/O error, a
        // RAISE(ROLLBACK)): nothing is left to commit or undo at this level
        return false;
    }
    if (depth == 1) {
        if (m_tx_poisoned) {
            // An inner level could not be undone (its ROLLBACK TO failed), so its writes are
            // still in here: the whole transaction rolls back instead of committing them
            LOG_MSG("KIOSK: Transaction not committed: an inner level could not be rolled back");
            commit = false;
        }
        m_tx_poisoned = false;
        if (commit && ExecuteSqlInternal("COMMIT;")) return true;
        if (InTransactionInternal()) ExecuteSqlInternal("ROLLBACK;");
        if (InTransactionInternal()) {
            LOG_MSG("KIOSK: ROLLBACK failed; the connection is still inside a transaction");
        }
        return false;
    }
    const std::string name = "kiosk_tx_" + std::to_string(depth);
    // In a poisoned transaction nothing commits: report this level as not committed (it is
    // rolled back with the outer one)
    if (m_tx_poisoned) commit = false;
    if (commit && ExecuteSqlInternal(("RELEASE " + name + ";").c_str())) return true;
    // ROLLBACK TO keeps the savepoint open; RELEASE then closes it (its changes already undone).
    // If ROLLBACK TO fails, RELEASE would merge this level's writes into the enclosing one:
    // the enclosing transaction is marked so that it can only roll back.
    if (!ExecuteSqlInternal(("ROLLBACK TO " + name + ";").c_str())) {
        m_tx_poisoned = true;
    }
    ExecuteSqlInternal(("RELEASE " + name + ";").c_str());
    return false;
}

KioskDatabase::Transaction::Transaction(KioskDatabase& db)
    : m_db(db), m_lock(db.m_mutex) {
    m_epoch = m_db.m_epoch;
    m_depth = m_db.BeginInternal();
}

KioskDatabase::Transaction::~Transaction() {
    if (!m_done && m_depth > 0) {
        const bool config_written = m_db.m_tx_config_written;
        m_db.EndInternal(m_depth, m_epoch, /*commit=*/false);
        // Calls inside it announced changes that are now undone. The config generation moves
        // only if kiosk_config was among them: it resets the UI's unsaved settings draft.
        m_db.NotifyChanged(config_written);
    }
}

bool KioskDatabase::Transaction::IsActive() const {
    return !m_done && m_depth > 0 && m_epoch == m_db.m_epoch && m_db.InTransactionInternal() &&
           !m_db.m_tx_poisoned;
}

bool KioskDatabase::Transaction::Commit() {
    if (m_done || m_depth <= 0) return false;
    if (m_epoch == m_db.m_epoch && m_depth != m_db.m_tx_depth) {
        // An inner transaction is still open. Leave this one pending: its destructor rolls it
        // back, so the connection is never left inside a transaction nobody will end.
        LOG_MSG("KIOSK: Transaction::Commit called while an inner transaction is open; not committed");
        return false;
    }
    m_done = true;
    const bool config_written = m_db.m_tx_config_written;
    const bool ok = m_db.EndInternal(m_depth, m_epoch, /*commit=*/true);
    // Either way, readers see the outcome now. UpdateConfig inside it already moved the config
    // generation; a rollback of that write moves it again.
    m_db.NotifyChanged(/*config_changed=*/config_written && !ok);
    // The transaction is over (committed or rolled back): let other threads in now, not at
    // destruction, so the caller may wait on a thread that reads the database
    m_lock.unlock();
    return ok;
}

bool KioskDatabase::IsOpen() const {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    return m_db != nullptr;
}

bool KioskDatabase::IsWritable() const {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    return m_db != nullptr && sqlite3_db_readonly(m_db, "main") == 0;
}

std::string KioskDatabase::GetActiveDatabasePath() const {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    return m_active_path;
}

std::string KioskDatabase::GetDefaultDatabasePath() {
    return KioskHost::GetDefaultDatabasePath();
}

constexpr int KioskDatabase::kSchemaVersion;
constexpr int KioskDatabase::kBusyTimeoutMs;

std::string KioskDatabase::GetCatalogId() const {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    return m_catalog_id;
}

int KioskDatabase::GetSchemaVersion() const {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    return m_schema_version;
}

KioskDbFallback KioskDatabase::GetFallbackReason() const {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    return m_fallback;
}

const char* KioskDatabase::DescribeFallback(KioskDbFallback reason) {
    switch (reason) {
    case KioskDbFallback::CANNOT_OPEN: return "file can't be opened";
    case KioskDbFallback::READ_ONLY: return "file is read-only";
    case KioskDbFallback::LOCKED: return "file is locked";
    case KioskDbFallback::NEWER_VERSION: return "file is from a newer version";
    case KioskDbFallback::SCHEMA_FAILED: return "file can't be read";
    case KioskDbFallback::DAMAGED: return "file is damaged";
    case KioskDbFallback::NONE: break;
    }
    return "no fallback";
}

bool KioskDatabase::Open(const std::string& db_path) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    return OpenInternal(db_path);
}

namespace {
// What a backup file is, read in one transaction (InspectBackup, below with the open helpers)
enum class BackupState {
    ABSENT,      // No backup
    USABLE,      // A sound kiosk catalog this build can open
    DAMAGED,     // Fails quick_check, or SQLite reports it corrupt / not a database
    NOT_CATALOG, // Sound but not a kiosk catalog (empty, foreign): as useless as a damaged one
    NEWER,       // A kiosk catalog from a newer build: keep it, never restore or replace it
    UNREADABLE   // Could not be read now (locked, I/O error): keep it, decide another time
};
struct BackupInfo {
    BackupState state = BackupState::ABSENT;
    long long generation = -1;
    std::string catalog_id;
    KioskDbFallback reason = KioskDbFallback::NONE; // For UNREADABLE
};
// A catalog's companion files: its WAL and index, or a rollback journal (left by a write in
// DELETE mode, when switching to WAL failed). Each belongs to its file and moves with it.
const char* const kSidecars[] = {"-wal", "-shm", "-journal"};
// With snapshot_to, a usable backup is also copied there (self-contained, WAL included) inside
// the same read transaction; a failed copy makes it UNREADABLE
BackupInfo InspectBackup(const std::string& bak, const std::string& snapshot_to = std::string());
std::string SetAsideBackup(const std::string& bak); // Moved-to path, or empty if it could not move
// Records the archive name of a backup being set aside until all of it has moved (or none has)
std::string SetAsidePendingFor(const std::string& bak) { return bak + ".setting-aside"; }
// The archive name in that record, if there is one this code could have written; empty if not
std::string RecordedSetAsideName(const std::string& bak) {
    std::string aside;
    if (!KioskHost::ReadFileToString(SetAsidePendingFor(bak), aside, 4096)) return std::string();
    while (!aside.empty() && (aside.back() == '\n' || aside.back() == '\r')) aside.pop_back();
    const std::string prefix = bak + ".damaged-";
    if (aside.compare(0, prefix.size(), prefix) != 0 || aside.find_first_of("/\\", prefix.size()) != std::string::npos) {
        return std::string();
    }
    return aside;
}
bool HasSidecars(const std::string& path);
std::string ReadCatalogIdOf(const std::string& path); // Best effort; empty if it cannot be read
bool CreateEmptyFileLike(const std::string& path, const std::string& model);
// "Recovery in progress": written durably before a recovery moves anything, removed once the
// catalog opens. A recovery cut short while the catalog is still missing is finished by the
// next start, and announced as a reset even if nothing else is left; one cut short after the
// restored copy was placed opens that copy without a notice.
std::string RecoveryMarkerFor(const std::string& path) { return path + ".recovering"; }
// False if it could not be recorded: then the recovery must not start, since a cut after it
// moved something could leave a reset nobody is told about
bool MarkRecoveryStarted(const std::string& path) {
    const std::string marker = RecoveryMarkerFor(path);
    if (KioskHost::FileExists(marker)) {
        // Left by an earlier start, whose directory sync may have failed: make it durable
        // before anything moves on the strength of it
        if (KioskSyncHostDirectoryOf(marker)) return true;
        LOG_MSG("KIOSK: Could not make the catalog recovery marker durable (%s); not recovering now", marker.c_str());
        return false;
    }
    KioskHost::RemoveFile(marker + ".kiosk-tmp"); // A temp file a cut left would block the write
    if (!KioskWriteHostFileAtomically(marker, "recovering\n")) {
        LOG_MSG("KIOSK: Could not record that the catalog recovery started (%s); not recovering now", marker.c_str());
        return false;
    }
    return true;
}
} // anonymous namespace

KioskDbRecoveryNote KioskDatabase::GetRecoveryNote() const {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    return m_recovery;
}

bool KioskDatabase::OpenInternal(const std::string& db_path) {
    if (m_db) {
        CloseInternal();
    }
    m_recovery = KioskDbRecoveryNote();

    const std::string path = db_path.empty() ? ":memory:" : db_path;
    const bool is_file = (path != ":memory:");
    KioskDbFallback failure = KioskDbFallback::NONE;
    const std::string bak = BackupPathFor(path);
    // Only a catalog that was already there is backed up: an empty one this Open creates must
    // never replace the last good backup. A 0-byte file (truncated) holds nothing either.
    bool existed = is_file && !KioskHost::IsFileConfirmedMissing(path) && !KioskHost::IsEmptyRegularFile(path);
    const bool interrupted = is_file && KioskHost::FileExists(RecoveryMarkerFor(path));
    if (is_file && !existed && (KioskHost::FileExists(bak) || HasSidecars(path) || interrupted)) {
        // The catalog is gone (or empty) but its backup or its sidecars are not, or a recovery
        // was cut short: e2fsck moving it to lost+found, a power cut mid-recovery. Restore the
        // backup rather than start empty, and keep any leftover WAL rather than let SQLite
        // delete it (or a rollback journal replay onto the restored copy).
        failure = RestoreMissingInternal(path, interrupted);
        existed = KioskHost::FileExists(path) && !KioskHost::IsEmptyRegularFile(path);
    }
    if (failure == KioskDbFallback::NONE) {
        failure = TryOpenInternal(path);
    }
    if (failure == KioskDbFallback::DAMAGED && is_file) {
        failure = RecoverDamagedInternal(path, /*older_than_backup=*/false);
    }
    bool refresh = (failure == KioskDbFallback::NONE && is_file && existed && m_recovery.kind != KioskDbRecovery::RESET);
    if (failure == KioskDbFallback::NONE && is_file && existed && m_recovery.kind == KioskDbRecovery::NONE) {
        // The backup decides whether this catalog may replace it
        const BackupInfo b = InspectBackup(bak);
        switch (b.state) {
        case BackupState::ABSENT:
            break;
        case BackupState::USABLE:
            if (b.catalog_id != m_catalog_id) {
                // Another catalog's backup (a different file put at this path): not ours to restore
                LOG_MSG("KIOSK: Backup '%s' belongs to another catalog; setting it aside", bak.c_str());
                m_recovery.damaged_backup = SetAsideBackup(bak); // Recorded; kind stays NONE
                refresh = !m_recovery.damaged_backup.empty();
            } else {
                const long long mine = ReadGenerationInternal();
                if (mine < 0) {
                    // The catalog's generation cannot be read: which is newer is unknown, so
                    // neither replace the catalog nor its backup
                    LOG_MSG("KIOSK: Could not read the generation of '%s'; leaving it and its backup as they are",
                            path.c_str());
                    refresh = false;
                } else if (b.generation < 0) {
                    // The backup's is malformed: every backup is written with a valid one, so the
                    // file is damaged. Kept aside with its rows (never restored over the
                    // catalog), and a fresh backup takes its place, so backups do not stop.
                    LOG_MSG("KIOSK: Catalog backup '%s' has a malformed generation; setting it aside", bak.c_str());
                    m_recovery.damaged_backup = SetAsideBackup(bak); // Recorded; kind stays NONE
                    refresh = !m_recovery.damaged_backup.empty();
                } else if (b.generation > mine) {
                    // Sound but older than its backup: it lost its WAL (cut off from it
                    // mid-recovery, or by e2fsck). Restore the backup instead of overwriting it.
                    LOG_MSG("KIOSK: Catalog '%s' is older than its backup (generation %lld < %lld)", path.c_str(), mine, b.generation);
                    // Recorded and staged while this sound catalog is still open: if either cannot
                    // be done now (a full disk), it stays in use as it is and the newer backup is
                    // kept for the next start (writes made now are then kept in the moved-aside
                    // copy, and the restore is announced)
                    std::string staged, damaged_backup;
                    KioskDbFallback staged_result = KioskDbFallback::CANNOT_OPEN;
                    if (MarkRecoveryStarted(path)) { // Logs its own failure
                        staged_result = StageBackupInternal(path, m_catalog_id, staged, damaged_backup);
                        if (staged_result != KioskDbFallback::NONE) {
                            LOG_MSG("KIOSK: Could not stage the backup of '%s' now (%s); using the catalog as it is",
                                    path.c_str(), DescribeFallback(staged_result));
                        }
                    }
                    if (staged_result != KioskDbFallback::NONE) {
                        refresh = false;
                    } else if (staged.empty()) {
                        // The backup turned out unusable after all (set aside, kept) or is gone:
                        // this catalog stays, and a fresh backup of it takes the backup's place
                        m_recovery.damaged_backup = damaged_backup;
                    } else {
                        CloseInternal();
                        failure = RecoverDamagedInternal(path, /*older_than_backup=*/true, staged);
                        // Refreshed only after a restore: a catalog kept as it is (it could not be
                        // moved aside) must not overwrite the newer backup
                        refresh = (failure == KioskDbFallback::NONE && m_recovery.kind == KioskDbRecovery::RESTORED_BACKUP);
                    }
                }
            }
            break;
        case BackupState::DAMAGED:
        case BackupState::NOT_CATALOG:
            // Kept, never overwritten. Recorded but not announced (kind stays NONE): the catalog
            // itself is sound, nothing the user sees changed, and a fresh backup replaces it now.
            m_recovery.damaged_backup = SetAsideBackup(bak);
            refresh = !m_recovery.damaged_backup.empty();
            break;
        case BackupState::NEWER:
        case BackupState::UNREADABLE:
            LOG_MSG("KIOSK: Leaving the catalog backup '%s' as it is (%s)", bak.c_str(),
                    b.state == BackupState::NEWER ? "from a newer version" : DescribeFallback(b.reason));
            refresh = false;
            break;
        }
    }
    if (failure != KioskDbFallback::NONE) {
        if (!is_file) return false;
        LOG_MSG("KIOSK: Falling back to in-memory database (:memory:): %s", DescribeFallback(failure));
        if (TryOpenInternal(":memory:") != KioskDbFallback::NONE) return false;
        m_fallback = failure;
        m_recovery = KioskDbRecoveryNote(); // Nothing was restored that this session will use
    } else {
        if (refresh) RefreshBackupInternal(path);
        // The catalog is open: any recovery is complete
        if (is_file && KioskHost::FileExists(RecoveryMarkerFor(path))) KioskHost::RemoveFile(RecoveryMarkerFor(path));
    }

    SeedDefaultData();
    NotifyChanged(/*config_changed=*/true); // A different database: every cached view is stale
    return true;
}

namespace {

// A failed statement's cause, as a fallback reason: a lock still held after the busy timeout
// is LOCKED, anything else (not a database, I/O error) is SCHEMA_FAILED
KioskDbFallback FailureForCode(int code) {
    switch (code & 0xff) {
    case SQLITE_BUSY:
    case SQLITE_LOCKED: return KioskDbFallback::LOCKED;
    case SQLITE_READONLY:
    case SQLITE_PERM: return KioskDbFallback::READ_ONLY;
    case SQLITE_CANTOPEN: return KioskDbFallback::CANNOT_OPEN;
    case SQLITE_CORRUPT:
    case SQLITE_NOTADB: return KioskDbFallback::DAMAGED;
    default: return KioskDbFallback::SCHEMA_FAILED;
    }
}
KioskDbFallback FailureFor(sqlite3* db) { return FailureForCode(sqlite3_errcode(db)); }

// PRAGMA quick_check on an open connection. DAMAGED only when SQLite reports damage (a problem
// row, SQLITE_CORRUPT, SQLITE_NOTADB); a lock or an I/O error says nothing about the file.
KioskDbFallback QuickCheckConnection(sqlite3* db) {
    sqlite3_stmt* st = nullptr;
    KioskDbFallback result = KioskDbFallback::SCHEMA_FAILED;
    if (sqlite3_prepare_v2(db, "PRAGMA quick_check;", -1, &st, nullptr) == SQLITE_OK) {
        const int rc = sqlite3_step(st);
        if (rc == SQLITE_ROW) {
            const unsigned char* v = sqlite3_column_text(st, 0);
            if (v == nullptr) {
                // Its text could not be had (out of memory): that says nothing about the file
                result = FailureForCode(sqlite3_errcode(db) == SQLITE_NOMEM ? SQLITE_NOMEM : SQLITE_ERROR);
            } else if (std::strcmp(reinterpret_cast<const char*>(v), "ok") != 0) {
                result = KioskDbFallback::DAMAGED;
            } else {
                result = sqlite3_step(st) == SQLITE_DONE ? KioskDbFallback::NONE : FailureFor(db);
            }
        } else {
            result = FailureFor(db);
        }
    } else {
        result = FailureFor(db);
    }
    sqlite3_finalize(st);
    return result;
}

// One kiosk_meta value: SQLITE_OK and out set (empty when the row is absent or NULL), or the
// SQLite error code: SQLITE_ERROR ("no such table") for a file that is not a catalog,
// SQLITE_NOMEM when the value could not be converted. The code is returned, not left on the
// connection, so finalizing cannot clear it.
int ReadMetaValue(sqlite3* db, const char* key, std::string& out) {
    out.clear();
    sqlite3_stmt* st = nullptr;
    int rc = sqlite3_prepare_v2(db, "SELECT value FROM kiosk_meta WHERE key = ?1;", -1, &st, nullptr);
    if (rc != SQLITE_OK) {
        sqlite3_finalize(st);
        return rc;
    }
    sqlite3_bind_text(st, 1, key, -1, SQLITE_STATIC);
    const int step = sqlite3_step(st);
    if (step == SQLITE_ROW) {
        const unsigned char* v = sqlite3_column_text(st, 0);
        if (v) {
            // All of it: a value with an embedded NUL must not read as its first part
            out.assign(reinterpret_cast<const char*>(v), static_cast<size_t>(sqlite3_column_bytes(st, 0)));
        } else if (sqlite3_errcode(db) == SQLITE_NOMEM || sqlite3_column_type(st, 0) != SQLITE_NULL) {
            // The conversion failed: a failed allocation can also leave the value reading as
            // NULL, so the connection's error code decides, not the type
            rc = SQLITE_NOMEM;
        }
    } else if (step != SQLITE_DONE) {
        rc = step;
    }
    sqlite3_finalize(st);
    return rc;
}

// The largest generation: ParseGeneration accepts up to it, and a refresh never writes past it
constexpr long long kMaxGeneration = 999999999999999999LL; // 18 digits

// A stored kiosk_meta 'generation': unset (empty) is 0; anything but a complete decimal of at
// most 18 digits is -1, so a malformed value never makes a catalog look older than its backup
long long ParseGeneration(const std::string& s) {
    if (s.empty()) return 0;
    if (s.size() > 18) return -1; // So at most kMaxGeneration
    long long v = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return -1;
        v = v * 10 + (c - '0');
    }
    return v;
}

// The generation stored in a catalog (0 when unset); -1 when it cannot be read or is malformed
long long ReadGeneration(sqlite3* db) {
    std::string value;
    return ReadMetaValue(db, "generation", value) == SQLITE_OK ? ParseGeneration(value) : -1;
}

// Whether the file has every table its schema version has (v2 has the eight below; v3 adds
// kiosk_publications): SQLITE_OK with out_complete set, or the SQLite error code of a failed
// query (a lock or an I/O error says nothing about the file). Migrating a file already at its
// version would not recreate a missing table.
constexpr int kPublicationsVersion = 3; // The schema version that added kiosk_publications
int CheckCatalogTables(sqlite3* db, int version, bool& out_complete) {
    out_complete = false;
    sqlite3_stmt* st = nullptr;
    int rc = sqlite3_prepare_v2(db,
                                "SELECT sum(name <> 'kiosk_publications'), sum(name = 'kiosk_publications') "
                                "FROM sqlite_master WHERE type = 'table' AND name IN ("
                                "'kiosk_config', 'media_pool', 'os_distributions', 'machines', 'catalog_items', "
                                "'caddy_bindings', 'software_signatures', 'kiosk_meta', 'kiosk_publications');",
                                -1, &st, nullptr);
    if (rc == SQLITE_OK) {
        const int step = sqlite3_step(st);
        if (step == SQLITE_ROW) {
            // sum() of no rows is NULL, which reads as 0
            out_complete = sqlite3_column_int(st, 0) == 8 && (version < kPublicationsVersion || sqlite3_column_int(st, 1) == 1);
        } else {
            rc = step;
        }
    }
    sqlite3_finalize(st);
    return rc;
}

// Copies the database open on src, as its read transaction sees it (WAL frames included), into
// a new self-contained file at to
bool SnapshotInto(sqlite3* src, const std::string& to, const std::string& model) {
    if (!CreateEmptyFileLike(to, model)) return false;
    sqlite3* dest = nullptr;
    bool ok = sqlite3_open(to.c_str(), &dest) == SQLITE_OK;
    if (ok) {
        sqlite3_backup* b = sqlite3_backup_init(dest, "main", src, "main");
        ok = b != nullptr && sqlite3_backup_step(b, -1) == SQLITE_DONE;
        ok = (b == nullptr || sqlite3_backup_finish(b) == SQLITE_OK) && ok;
    }
    ok = (sqlite3_close_v2(dest) == SQLITE_OK) && ok;
    for (const char* s : kSidecars) {
        if (KioskHost::FileExists(to + s)) KioskHost::RemoveFile(to + s);
    }
    return ok;
}

// Every check in one read transaction, so a lock taken by another process between two checks
// cannot turn "busy" into "not a catalog"
BackupInfo InspectBackup(const std::string& bak, const std::string& snapshot_to) {
    BackupInfo info;
    const std::string pending = SetAsidePendingFor(bak);
    if (KioskHost::IsFileConfirmedMissing(bak)) {
        // A set-aside that moved everything but was cut before forgetting its archive name. Kept
        // while sidecars are still beside the missing file: they follow it (SettleBackupSidecars)
        if (!HasSidecars(bak)) KioskHost::RemoveFile(pending);
        return info; // ABSENT
    }
    if (KioskHost::FileExists(pending)) {
        const std::string aside = RecordedSetAsideName(bak);
        if (aside.empty() || KioskHost::FileExists(aside)) {
            // Not a record this code wrote, or one whose move finished (the archive's main file
            // is there): stale. Forgetting it is all that is left to do.
            LOG_MSG("KIOSK: Dropping a stale set-aside record for '%s'", bak.c_str());
            KioskHost::RemoveFile(pending);
        } else {
            // An earlier set-aside could neither finish nor undo its moves: part of this backup
            // (its WAL) is already under the archive name. Never read as a backup; set aside
            // again, to the same name.
            LOG_MSG("KIOSK: Setting the catalog backup '%s' aside was not finished; finishing it", bak.c_str());
            info.state = BackupState::NOT_CATALOG;
            return info;
        }
    }
    sqlite3* db = nullptr;
    if (sqlite3_open_v2(bak.c_str(), &db, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) {
        sqlite3_close(db);
        info.state = BackupState::UNREADABLE;
        info.reason = KioskDbFallback::CANNOT_OPEN;
        return info;
    }
    sqlite3_busy_timeout(db, KioskDatabase::kBusyTimeoutMs);
    KioskDbFallback r = (sqlite3_exec(db, "BEGIN;", nullptr, nullptr, nullptr) == SQLITE_OK) ? KioskDbFallback::NONE : FailureFor(db);
    if (r == KioskDbFallback::NONE) r = QuickCheckConnection(db);
    bool decided = false;
    int version = -1;
    if (r == KioskDbFallback::NONE) {
        sqlite3_stmt* st = nullptr;
        if (sqlite3_prepare_v2(db, "PRAGMA user_version;", -1, &st, nullptr) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW) {
            version = sqlite3_column_int(st, 0);
        } else {
            r = FailureFor(db);
        }
        sqlite3_finalize(st);
        if (r == KioskDbFallback::NONE && version > KioskDatabase::kSchemaVersion) {
            info.state = BackupState::NEWER;
            decided = true;
        } else if (r == KioskDbFallback::NONE && version < 1) {
            info.state = BackupState::NOT_CATALOG;
            decided = true;
        }
    }
    if (r == KioskDbFallback::NONE && !decided) {
        std::string generation;
        const int gen_rc = ReadMetaValue(db, "generation", generation);
        int rc = gen_rc;
        if (rc == SQLITE_OK) rc = ReadMetaValue(db, "catalog_id", info.catalog_id);
        bool complete = false;
        if (rc == SQLITE_OK && !info.catalog_id.empty()) rc = CheckCatalogTables(db, version, complete);
        if (gen_rc == SQLITE_ERROR) {
            // The first kiosk_meta query failed to prepare: no kiosk_meta, some other database.
            // A later failure, with kiosk_meta proven there, is an error, not a verdict.
            info.state = BackupState::NOT_CATALOG;
            decided = true;
        } else if (rc != SQLITE_OK) {
            // Could not be checked now: UNREADABLE, nothing moves (SQLITE_CORRUPT/NOTADB make it
            // DAMAGED, which is set aside like any damaged backup)
            r = FailureForCode(rc);
        } else if (info.catalog_id.empty() || !complete) {
            // A kiosk_meta alone (or one with no identity), or a table of its version missing:
            // not a library to restore
            info.state = BackupState::NOT_CATALOG;
            decided = true;
        } else {
            // -1 when malformed: then it is never taken as newer than the catalog
            info.generation = ParseGeneration(generation);
        }
    }
    if (r == KioskDbFallback::NONE && !decided && !snapshot_to.empty() && !SnapshotInto(db, snapshot_to, bak)) {
        // The same snapshot the checks above read, or nothing
        LOG_MSG("KIOSK: Could not copy the catalog backup '%s'", bak.c_str());
        KioskHost::RemoveFile(snapshot_to);
        r = KioskDbFallback::SCHEMA_FAILED;
    }
    sqlite3_exec(db, "COMMIT;", nullptr, nullptr, nullptr);
    sqlite3_close(db);
    if (decided) return info;
    if (r == KioskDbFallback::DAMAGED) {
        info.state = BackupState::DAMAGED;
    } else if (r != KioskDbFallback::NONE) {
        info.state = BackupState::UNREADABLE;
        info.reason = r;
    } else {
        info.state = BackupState::USABLE;
    }
    return info;
}

bool HasSidecars(const std::string& path) {
    for (const char* s : kSidecars) {
        if (KioskHost::FileExists(path + s)) return true;
    }
    return false;
}

// Read from a damaged file, so trusted only in NewCatalogId's form (32 lowercase hex digits): a
// flipped bit elsewhere in it must not make the file's own backup look like another catalog's
std::string ReadCatalogIdOf(const std::string& path) {
    sqlite3* db = nullptr;
    std::string id;
    if (sqlite3_open_v2(path.c_str(), &db, SQLITE_OPEN_READONLY, nullptr) == SQLITE_OK) {
        sqlite3_busy_timeout(db, KioskDatabase::kBusyTimeoutMs);
        if (ReadMetaValue(db, "catalog_id", id) != SQLITE_OK) id.clear();
    }
    sqlite3_close(db);
    bool well_formed = id.size() == 32;
    for (size_t i = 0; well_formed && i < id.size(); ++i) {
        well_formed = (id[i] >= '0' && id[i] <= '9') || (id[i] >= 'a' && id[i] <= 'f');
    }
    return well_formed ? id : std::string();
}

// Creates an empty file at path that is never readable by anyone model's permissions exclude
// (POSIX; on Windows the folder's permissions apply), so a copy of the catalog is never
// published wider than it.
// It is created owner-only; group bits are kept only when the copy's group is model's (a new file
// can take another group: the process's, or a setgid folder's). The owner can always read and
// write it: the copy is written and synced after this, and a restored catalog must be writable
// (a read-only backup still restores).
bool CreateEmptyFileLike(const std::string& path, const std::string& model) {
#if defined(_WIN32)
    (void)model;
    std::FILE* f = KioskHost::OpenFile(path, "wx");
    return f != nullptr && std::fclose(f) == 0;
#else
    struct stat st;
    const bool have_model = ::stat(model.c_str(), &st) == 0;
    mode_t mode = (have_model ? (st.st_mode & 0666) : 0600) | 0600;
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    struct stat mine;
    bool same_group = have_model && ::fstat(fd, &mine) == 0 && mine.st_gid == st.st_gid;
    if (have_model && !same_group && (mode & 0060) != 0) {
        same_group = ::fchown(fd, static_cast<uid_t>(-1), st.st_gid) == 0; // Allowed if we are in it
    }
    if (!same_group) mode &= ~static_cast<mode_t>(0070);
    const bool ok = ::fchmod(fd, mode) == 0; // Exactly mode: the umask applies to the catalog itself
    return (::close(fd) == 0) && ok;
#endif
}

// "Not a database" is damage only for a file that was ours: SQLite's header, a zeroed first page
// (torn), or a backup beside it. Anything else passed to -kiosk-db is left as it is.
bool LooksLikeAKioskCatalog(const std::string& path, const std::string& backup) {
    if (!KioskHost::FileExists(path)) return false; // A FIFO or device: never ours, never opened
    unsigned char hdr[16] = {0};
    size_t n = 0;
    if (std::FILE* f = KioskHost::OpenFile(path, "rb")) {
        n = std::fread(hdr, 1, sizeof(hdr), f);
        std::fclose(f);
    }
    if (n == sizeof(hdr) && std::memcmp(hdr, "SQLite format 3\0", 16) == 0) return true;
    bool zeroed = (n == sizeof(hdr));
    for (size_t i = 0; i < n; ++i) zeroed = zeroed && hdr[i] == 0;
    return zeroed || KioskHost::FileExists(backup);
}

// A name no other process or earlier crash uses: "<base>-<pid>-<random>"
std::string UniqueTempPath(const std::string& base) {
    static std::atomic<unsigned> counter(0);
    std::random_device rd;
#if defined(_WIN32)
    const unsigned long pid = static_cast<unsigned long>(GetCurrentProcessId());
#else
    const unsigned long pid = static_cast<unsigned long>(getpid());
#endif
    return base + "-" + std::to_string(pid) + "-" + std::to_string(rd()) + "-" + std::to_string(counter++);
}

// Puts staged over path durably. A failed directory sync after the rename still counts: the
// file is in place, only the rename's durability is unconfirmed.
bool PlaceStagedFile(const std::string& staged, const std::string& path) {
    if (KioskReplaceHostFileDurably(staged, path)) return true;
    return KioskHost::FileExists(path) && !KioskHost::FileExists(staged);
}

// "<path>.damaged-20261209T101500Z" (with "-2", "-3", ... if taken)
std::string DamagedCopyPath(const std::string& path) {
    const std::time_t now = std::time(nullptr);
    std::tm utc = {};
#if defined(_WIN32)
    gmtime_s(&utc, &now);
#else
    gmtime_r(&now, &utc);
#endif
    char stamp[32] = {0};
    std::strftime(stamp, sizeof(stamp), "%Y%m%dT%H%M%SZ", &utc);
    const std::string base = path + ".damaged-" + stamp;
    std::string candidate = base;
    // Taken if the name or any sidecar of it is (a partial earlier move can leave only those)
    for (int n = 2; KioskHost::FileExists(candidate) || HasSidecars(candidate); ++n) {
        candidate = base + "-" + std::to_string(n);
    }
    return candidate;
}

// Folds what a backup's -wal holds into the backup file itself (SQLite rolls back a hot
// -journal as it opens it), so no WAL is left for a new backup to meet and the old backup stays
// complete if its replacement then fails. A -shm is only an index: never removed (another
// connection may have it mapped); SQLite rebuilds it, and a rollback-mode file ignores it.
// Orphans of a backup that is gone are set aside, kept. False, with the backup left as it was,
// if the WAL cannot be folded now (another connection holds the backup, or it is read-only).
bool SettleBackupSidecars(const std::string& bak) {
    const auto pending = [&bak]() {
        return KioskHost::FileExists(bak + "-wal") || KioskHost::FileExists(bak + "-journal");
    };
    if (!pending()) return true;
    if (KioskHost::IsFileConfirmedMissing(bak)) {
        // To the archive an unfinished set-aside recorded, if any: the pieces stay together
        std::string aside = RecordedSetAsideName(bak);
        if (aside.empty() || KioskHost::FileExists(aside)) aside = DamagedCopyPath(bak);
        for (const char* s : kSidecars) {
            if (KioskHost::FileExists(bak + s) && !KioskHost::RenameFile(bak + s, aside + s)) {
                LOG_MSG("KIOSK: Could not set the leftover '%s%s' aside; not writing a backup", bak.c_str(), s);
                return false;
            }
        }
        KioskHost::RemoveFile(SetAsidePendingFor(bak));
        LOG_MSG("KIOSK: Leftovers of a missing catalog backup set aside as '%s'", aside.c_str());
        return true;
    }
    sqlite3* db = nullptr;
    bool ok = sqlite3_open_v2(bak.c_str(), &db, SQLITE_OPEN_READWRITE, nullptr) == SQLITE_OK;
    const char* why = "it could not be opened";
    if (ok && sqlite3_db_readonly(db, "main") != 0) {
        ok = false;
        why = "it is read-only";
    }
    if (ok) {
        sqlite3_busy_timeout(db, KioskDatabase::kBusyTimeoutMs);
        // Reading the schema rolls back a hot -journal; leaving WAL mode checkpoints the whole
        // WAL (synced) and deletes it
        ok = sqlite3_exec(db, "SELECT count(*) FROM sqlite_master; PRAGMA journal_mode = DELETE;", nullptr, nullptr,
                          nullptr) == SQLITE_OK;
        why = "another connection holds it";
    }
    ok = (sqlite3_close_v2(db) == SQLITE_OK) && ok;
    if (ok && pending()) ok = false;
    if (!ok) LOG_MSG("KIOSK: Could not fold the old catalog backup's WAL into '%s' (%s); not refreshing it", bak.c_str(), why);
    return ok;
}

// The backup's sidecars move first, under the same archive name: a new backup published at the
// old name must not find (and replay) the old one's WAL. If any move fails, the sidecars already
// moved are put back and the caller publishes no replacement.
std::mutex g_backup_rename_fault_mutex;
std::function<bool(const std::string&)> g_backup_rename_fault;

bool RenameBackupFile(const std::string& from, const std::string& to) {
    {
        std::lock_guard<std::mutex> lock(g_backup_rename_fault_mutex);
        if (g_backup_rename_fault && g_backup_rename_fault(from)) return false; // Test hook
    }
    return KioskHost::RenameFile(from, to);
}

std::string SetAsideBackup(const std::string& bak) {
    const std::string pending = SetAsidePendingFor(bak);
    // An earlier attempt that could neither finish nor undo its moves recorded its archive name:
    // the rest of the backup follows what already moved there. Never onto a main file already
    // there (a finished archive; POSIX rename would replace it).
    std::string aside = RecordedSetAsideName(bak);
    if (!aside.empty() && KioskHost::FileExists(aside)) aside.clear();
    if (!aside.empty() && !KioskSyncHostDirectoryOf(pending)) {
        // Its write may have failed at the directory sync: make it durable before moving more
        LOG_MSG("KIOSK: Could not make the set-aside record of '%s' durable; leaving the backup as it is", bak.c_str());
        return std::string();
    }
    if (aside.empty()) {
        aside = DamagedCopyPath(bak);
        KioskHost::RemoveFile(pending + ".kiosk-tmp"); // A temp file a cut left would block the write
        if (!KioskWriteHostFileAtomically(pending, aside + "\n")) {
            LOG_MSG("KIOSK: Could not record setting the catalog backup '%s' aside; leaving it as it is", bak.c_str());
            return std::string();
        }
    }
    std::vector<const char*> moved;
    bool ok = true;
    for (const char* s : kSidecars) {
        if (!KioskHost::FileExists(bak + s)) continue;
        if (!RenameBackupFile(bak + s, aside + s)) {
            LOG_MSG("KIOSK: Could not set '%s%s' aside", bak.c_str(), s);
            ok = false;
            break;
        }
        moved.push_back(s);
    }
    if (ok && RenameBackupFile(bak, aside)) {
        KioskHost::RemoveFile(pending); // Back if a cut loses this: InspectBackup then drops it
        LOG_MSG("KIOSK: Catalog backup '%s' set aside as '%s'", bak.c_str(), aside.c_str());
        return aside;
    }
    // The backup stays: put back the sidecars already moved, so its WAL stays with it. If one
    // cannot go back, the record stays: the backup is then never read as one, and the next
    // attempt moves the rest to the same archive name.
    bool undone = true;
    for (const char* s : moved) {
        if (!RenameBackupFile(aside + s, bak + s)) {
            LOG_MSG("KIOSK: Could not put '%s%s' back beside the catalog backup", aside.c_str(), s);
            undone = false;
        }
    }
    // Forgotten only when nothing of the backup is under the archive name, including what an
    // earlier attempt left there
    if (undone && !KioskHost::FileExists(aside) && !HasSidecars(aside)) KioskHost::RemoveFile(pending);
    LOG_MSG("KIOSK: Could not set the catalog backup '%s' aside; leaving it as it is", bak.c_str());
    return std::string();
}

} // anonymous namespace

// Stages a copy of the backup beside path, if the backup is usable. NONE with an empty staged
// path: there is no backup, or it is damaged (then moved aside, kept). Any other result: the
// backup may be fine but could not be read or copied now; nothing may be replaced.
KioskDbFallback KioskDatabase::StageBackupInternal(const std::string& path, const std::string& expected_id,
                                                    std::string& out_staged, std::string& out_damaged_backup) {
    out_staged.clear();
    out_damaged_backup.clear();
    const std::string bak = BackupPathFor(path);
    // Staged by SQLite from the same read transaction the checks use: the copy holds exactly
    // what passed them, its WAL frames included
    const std::string staged = UniqueTempPath(path + ".restore");
    const BackupInfo b = InspectBackup(bak, staged);
    if (b.state == BackupState::USABLE && !expected_id.empty() && b.catalog_id != expected_id) {
        // Another catalog's backup: not this library's to restore. Kept aside like a damaged one.
        LOG_MSG("KIOSK: Catalog backup '%s' belongs to another catalog; not using it", bak.c_str());
        KioskHost::RemoveFile(staged);
        out_damaged_backup = SetAsideBackup(bak);
        return out_damaged_backup.empty() ? KioskDbFallback::DAMAGED : KioskDbFallback::NONE;
    }
    switch (b.state) {
    case BackupState::ABSENT:
        return KioskDbFallback::NONE;
    case BackupState::DAMAGED:
    case BackupState::NOT_CATALOG:
        // Damaged, empty or foreign: as useless as each other; kept aside, never overwritten
        out_damaged_backup = SetAsideBackup(bak);
        return out_damaged_backup.empty() ? KioskDbFallback::DAMAGED : KioskDbFallback::NONE;
    case BackupState::NEWER:
        // From a newer version: this build cannot open it. Keep everything as it is.
        LOG_MSG("KIOSK: Catalog backup '%s' is from a newer version; not using it", bak.c_str());
        return KioskDbFallback::NEWER_VERSION;
    case BackupState::UNREADABLE:
        LOG_MSG("KIOSK: Catalog backup '%s' cannot be checked now: %s", bak.c_str(), DescribeFallback(b.reason));
        return b.reason != KioskDbFallback::NONE ? b.reason : KioskDbFallback::SCHEMA_FAILED;
    case BackupState::USABLE:
        break;
    }
    out_staged = staged;
    return KioskDbFallback::NONE;
}

KioskDbFallback KioskDatabase::RestoreMissingInternal(const std::string& path, bool interrupted) {
    // Before anything moves: a cut from here on is finished next start
    if (!MarkRecoveryStarted(path)) return KioskDbFallback::CANNOT_OPEN;
    std::string staged, damaged_backup;
    // The lost file's identity is unknown: any usable backup at its path is its backup
    const KioskDbFallback staged_result = StageBackupInternal(path, std::string(), staged, damaged_backup);
    if (staged_result != KioskDbFallback::NONE) return staged_result;
    // A -wal, -shm or -journal left behind belongs to the lost file: SQLite would replay it onto
    // the restored copy. Move them aside (kept) before the copy goes in; if they cannot be
    // moved, place nothing.
    std::string leftovers;
    for (const char* s : kSidecars) {
        if (!KioskHost::FileExists(path + s)) continue;
        if (leftovers.empty()) leftovers = DamagedCopyPath(path);
        if (!KioskHost::RenameFile(path + s, leftovers + s)) {
            if (!staged.empty()) KioskHost::RemoveFile(staged);
            LOG_MSG("KIOSK: Could not move the leftover '%s%s' aside; not restoring the catalog", path.c_str(), s);
            return KioskDbFallback::SCHEMA_FAILED;
        }
    }
    m_recovery.leftover_sidecars = leftovers; // Only sidecars: the main file was already gone
    if (staged.empty()) {
        // No backup, or a damaged one (kept aside): nothing to restore, start empty. Say so only
        // if something was left of the old catalog, or an earlier recovery had started.
        if (!leftovers.empty() || !damaged_backup.empty() || interrupted) {
            m_recovery.kind = KioskDbRecovery::RESET;
            m_recovery.damaged_backup = damaged_backup;
            LOG_MSG("KIOSK: Catalog '%s' was missing and had no usable backup; started a new catalog", path.c_str());
        }
        return KioskDbFallback::NONE;
    }
    if (!PlaceStagedFile(staged, path)) {
        KioskHost::RemoveFile(staged);
        LOG_MSG("KIOSK: Could not restore the missing catalog '%s' from its backup", path.c_str());
        return KioskDbFallback::SCHEMA_FAILED;
    }
    m_recovery.kind = KioskDbRecovery::RESTORED_BACKUP;
    LOG_MSG("KIOSK: Catalog '%s' was missing; restored the last backup", path.c_str());
    return KioskDbFallback::NONE;
}

// The order makes every step safe to interrupt: the replacement is staged before anything moves;
// the main file moves first, then its -wal and -shm. A cut after the main move leaves no catalog
// beside a backup, which the next start restores (RestoreMissingInternal moves the leftover
// sidecars aside first). older_than_backup: the file is sound but holds less than the backup.
KioskDbFallback KioskDatabase::RecoverDamagedInternal(const std::string& path, bool older_than_backup,
                                                      const std::string& prestaged) {
    std::string staged, damaged_backup;
    if (older_than_backup) {
        // Recorded and staged by the caller while the file was still open; without a staged
        // copy there is nothing to put in place of a sound file
        if (prestaged.empty()) return TryOpenInternal(path);
        staged = prestaged;
    } else {
        if (!LooksLikeAKioskCatalog(path, BackupPathFor(path))) {
            LOG_MSG("KIOSK: '%s' is not a kiosk catalog; leaving it as it is", path.c_str());
            return KioskDbFallback::SCHEMA_FAILED;
        }
        // Its identity, if it can still be read: a backup of another catalog must not replace it
        const std::string expected_id = ReadCatalogIdOf(path);
        if (!MarkRecoveryStarted(path)) return KioskDbFallback::DAMAGED;
        const KioskDbFallback staged_result = StageBackupInternal(path, expected_id, staged, damaged_backup);
        if (staged_result != KioskDbFallback::NONE) return staged_result;
    }

    // Keep the damaged file with the WAL and index that belong to it, for repair by hand; a -wal
    // left in place would be replayed onto the replacement
    const std::string damaged = DamagedCopyPath(path);
    if (!KioskHost::RenameFile(path, damaged)) {
        if (!staged.empty()) KioskHost::RemoveFile(staged);
        LOG_MSG("KIOSK: Catalog '%s' could not be moved aside (in use?)", path.c_str());
        // A sound (older) catalog: nothing has moved, so keep using it as it is. The caller sees
        // no restore and keeps the newer backup for the next start.
        return older_than_backup ? TryOpenInternal(path) : KioskDbFallback::DAMAGED;
    }
    for (const char* s : kSidecars) {
        if (KioskHost::FileExists(path + s) && !KioskHost::RenameFile(path + s, damaged + s)) {
            // The catalog is already aside: the next start finds it missing and restores the
            // backup, moving this sidecar aside first
            if (!staged.empty()) KioskHost::RemoveFile(staged);
            LOG_MSG("KIOSK: Could not move '%s%s' aside; the next start restores the backup", path.c_str(), s);
            return KioskDbFallback::DAMAGED;
        }
    }
    KioskSyncHostDirectoryOf(path);

    if (!staged.empty() && !PlaceStagedFile(staged, path)) {
        KioskHost::RemoveFile(staged);
        LOG_MSG("KIOSK: Could not put the catalog backup in place of '%s'", path.c_str());
        return KioskDbFallback::SCHEMA_FAILED; // The next start restores it (catalog missing, backup there)
    }
    const KioskDbFallback result = TryOpenInternal(path); // The restored copy, or a new catalog
    if (result != KioskDbFallback::NONE) return result;
    m_recovery.kind = staged.empty() ? KioskDbRecovery::RESET : KioskDbRecovery::RESTORED_BACKUP;
    m_recovery.damaged_copy = damaged;
    m_recovery.damaged_backup = damaged_backup;
    LOG_MSG("KIOSK: %s catalog moved to '%s'; %s", older_than_backup ? "Outdated" : "Damaged", damaged.c_str(),
            staged.empty() ? "no usable backup, started a new catalog" : "restored the last backup");
    return KioskDbFallback::NONE;
}

long long KioskDatabase::ReadGenerationInternal() {
    return m_db ? ReadGeneration(m_db) : -1;
}

// After a clean open of a catalog that was already there: VACUUM INTO a temporary file, then
// fsync and rename it over the backup, so a power cut leaves the previous backup or the new one
void KioskDatabase::RefreshBackupInternal(const std::string& path) {
    if (!m_db || sqlite3_db_readonly(m_db, "main") != 0) return;
    const std::string bak = BackupPathFor(path);
    const std::string tmp = UniqueTempPath(bak + ".tmp"); // Two processes must not share it
    // Bump the generation first, committed (durable before it returns): the backup carries it,
    // and a catalog that later reverts to an older state reads lower than its backup
    const long long next = ReadGenerationInternal() + 1;
    sqlite3_stmt* st = nullptr;
    if (next < 1 || next > kMaxGeneration || // Unreadable, or exhausted: a value the next open could not read back
        sqlite3_prepare_v2(m_db, "INSERT OR REPLACE INTO kiosk_meta (key, value) VALUES ('generation', ?1);", -1, &st, nullptr) != SQLITE_OK ||
        sqlite3_bind_int64(st, 1, static_cast<sqlite3_int64>(next)) != SQLITE_OK ||
        sqlite3_step(st) != SQLITE_DONE) {
        sqlite3_finalize(st);
        LOG_MSG("KIOSK: Could not record the catalog generation; not refreshing the backup '%s'", bak.c_str());
        return;
    }
    sqlite3_finalize(st);
    st = nullptr;
    // VACUUM INTO accepts an existing empty file: create it no more readable than the catalog
    bool ok = CreateEmptyFileLike(tmp, path) &&
              sqlite3_prepare_v2(m_db, "VACUUM INTO ?1;", -1, &st, nullptr) == SQLITE_OK &&
              sqlite3_bind_text(st, 1, tmp.c_str(), -1, SQLITE_TRANSIENT) == SQLITE_OK &&
              sqlite3_step(st) == SQLITE_DONE;
    sqlite3_finalize(st);
    // The old backup's -wal (a backup opened as a catalog, or read while it had one) would be
    // replayed onto the new file, which shares nothing with it: folded into the old backup
    // first, so a failed replacement still leaves it complete.
    ok = ok && SettleBackupSidecars(bak);
    ok = ok && KioskReplaceHostFileDurably(tmp, bak);
    if (!ok) {
        LOG_MSG("KIOSK: Could not refresh the catalog backup '%s'", bak.c_str());
        KioskHost::RemoveFile(tmp);
    }
}

// Opens path and brings its schema to kSchemaVersion. On failure nothing is left open.
KioskDbFallback KioskDatabase::TryOpenInternal(const std::string& path) {
    if (sqlite3_open(path.c_str(), &m_db) != SQLITE_OK) {
        LOG_MSG("KIOSK: Failed to open SQLite database '%s': %s", path.c_str(), m_db ? sqlite3_errmsg(m_db) : "out of memory");
        CloseInternal();
        return KioskDbFallback::CANNOT_OPEN;
    }

    // Wait out a brief lock (a previous kiosk process still closing the file) instead of failing
    sqlite3_busy_timeout(m_db, kBusyTimeoutMs);
    // A torn write (a power cut mid-commit, a bad sector) can leave a file that opens and reads
    // its version but fails later, far from here. Check it before anything writes to it.
    if (path != ":memory:") {
        const KioskDbFallback check = QuickCheckConnection(m_db);
        if (check != KioskDbFallback::NONE) {
            LOG_MSG("KIOSK: Catalog '%s' failed its integrity check: %s", path.c_str(), DescribeFallback(check));
            // Closing would checkpoint a hot WAL into the damaged file and delete the WAL: keep
            // both as they are, for the copy set aside for repair
            sqlite3_db_config(m_db, SQLITE_DBCONFIG_NO_CKPT_ON_CLOSE, 1, static_cast<int*>(nullptr));
            CloseInternal();
            return check;
        }
    }
    ExecuteSqlInternal("PRAGMA foreign_keys = ON;");

    const KioskDbFallback migrated = MigrateSchemaInternal();
    if (migrated != KioskDbFallback::NONE) {
        LOG_MSG("KIOSK: Cannot use the schema in '%s': %s", path.c_str(), DescribeFallback(migrated));
        CloseInternal();
        return migrated;
    }
    {
        sqlite3_stmt* st = nullptr;
        if (sqlite3_prepare_v2(m_db, "SELECT value FROM kiosk_meta WHERE key = 'catalog_id';", -1, &st, nullptr) == SQLITE_OK &&
            sqlite3_step(st) == SQLITE_ROW) {
            const unsigned char* v = sqlite3_column_text(st, 0);
            m_catalog_id = v ? reinterpret_cast<const char*>(v) : "";
        }
        sqlite3_finalize(st);
    }

    // WAL only once the file is known to be ours: switching the journal mode writes to it
    // (and does not apply to :memory:)
    if (path != ":memory:") {
        ExecuteSqlInternal("PRAGMA journal_mode = WAL;");
        // Every commit durable before it returns. The Mode B import's two-phase commit with the
        // guest disk depends on it: the disk's FAT commit is finalized only after the catalog
        // commit returns. EXTRA, not FULL: if the WAL switch above failed (another connection
        // held the file), the file stays in DELETE mode, where only EXTRA syncs the directory
        // after the rollback journal is unlinked. In WAL mode EXTRA behaves as FULL.
        ExecuteSqlInternal("PRAGMA synchronous = EXTRA;");
    }

    LOG_MSG("KIOSK: Opened SQLite database '%s' (SQLite v%s, schema v%d)", path.c_str(), sqlite3_libversion(), m_schema_version);
    m_active_path = path;
    return KioskDbFallback::NONE;
}

void KioskDatabase::Close() {
    NotifyChanged(/*config_changed=*/true);
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    CloseInternal();
}

void KioskDatabase::CloseInternal() {
    if (m_db) {
        sqlite3_close_v2(m_db); // Rolls back a transaction still open on it
        m_db = nullptr;
    }
    m_tx_depth = 0;
    m_tx_poisoned = false;
    m_tx_config_written = false;
    ++m_epoch;
    m_active_path.clear();
    m_schema_version = 0;
    m_catalog_id.clear();
    m_fallback = KioskDbFallback::NONE;
}

std::string KioskDatabase::GetSQLiteVersion() const {
    return sqlite3_libversion();
}

namespace {

// Schema version 1: the tables as they stood when versioning was added (Phase 9 part 12).
// Files from before then read user_version 0 and differ only by media_pool.media_group.
const char* const kBaselineSchemaSql =
        "-- 1. Kiosk Global Configuration\n"
        "CREATE TABLE IF NOT EXISTS kiosk_config (\n"
        "    id INTEGER PRIMARY KEY CHECK (id = 1),\n"
        "    boot_timeout_sec INTEGER NOT NULL DEFAULT 30,\n"
        "    default_boot_action TEXT NOT NULL DEFAULT 'DEFAULT_DOSBOX'\n"
        "        CHECK (default_boot_action IN ('DEFAULT_DOSBOX', 'LAST_PLAYED', 'SPECIFIC_MACHINE', 'SPECIFIC_ITEM')),\n"
        "    default_target_uuid TEXT,\n"
        "    overlay_hotkey TEXT NOT NULL DEFAULT 'F12+D',\n"
        "    default_caddy_view TEXT NOT NULL DEFAULT 'SKEUOMORPHIC'\n"
        "        CHECK (default_caddy_view IN ('SKEUOMORPHIC', 'LIST')),\n"
        "    auto_mount_usb_docs BOOLEAN NOT NULL DEFAULT 1,\n"
        "    theme_name TEXT NOT NULL DEFAULT 'crt_amber'\n"
        ");\n"
        "\n"
        "-- 2. Media Pool\n"
        "CREATE TABLE IF NOT EXISTS media_pool (\n"
        "    id TEXT PRIMARY KEY,\n"
        "    file_path TEXT NOT NULL UNIQUE,\n"
        "    file_sha1 TEXT,\n"
        "    media_type TEXT NOT NULL CHECK (media_type IN ('FLOPPY_525_360K', 'FLOPPY_525_1200K', 'FLOPPY_35_720K', 'FLOPPY_35_1440K', 'FLOPPY_35_2880K', 'CDROM_ISO', 'CDROM_CUE', 'HDD_IMG')),\n"
        "    physical_style TEXT NOT NULL DEFAULT 'BEIGE_35' CHECK (physical_style IN ('CHARCOAL_525', 'BEIGE_35', 'BLUE_35', 'BLACK_35', 'JEWEL_CD', 'GOLD_CD')),\n"
        "    volume_label TEXT,\n"
        "    label_title TEXT NOT NULL,\n"
        "    label_subtitle TEXT,\n"
        "    media_group TEXT DEFAULT '',\n"
        "    label_font_style TEXT NOT NULL DEFAULT 'DOT_MATRIX' CHECK (label_font_style IN ('DOT_MATRIX', 'HANDWRITTEN', 'PRINTED_OEM')),\n"
        "    has_redbook_audio BOOLEAN NOT NULL DEFAULT 0,\n"
        "    is_write_protected BOOLEAN NOT NULL DEFAULT 0,\n"
        "    is_removable_usb BOOLEAN NOT NULL DEFAULT 0,\n"
        "    created_at DATETIME NOT NULL DEFAULT CURRENT_TIMESTAMP\n"
        ");\n"
        "\n"
        "-- 3. Operating System Distributions\n"
        "CREATE TABLE IF NOT EXISTS os_distributions (\n"
        "    id TEXT PRIMARY KEY,\n"
        "    display_name TEXT NOT NULL,\n"
        "    os_family TEXT NOT NULL CHECK (os_family IN ('MSDOS', 'FREEDOS', 'WIN3X', 'WIN9X')),\n"
        "    min_archetype_tier INTEGER NOT NULL,\n"
        "    recommended_hdd_mb INTEGER NOT NULL,\n"
        "    filesystem_type TEXT NOT NULL CHECK (filesystem_type IN ('FAT12', 'FAT16', 'FAT32')),\n"
        "    install_strategy TEXT NOT NULL CHECK (install_strategy IN ('FLOPPY_SEQUENCE', 'BOOTABLE_CD', 'WIN9X_CAB_PRECOPY', 'PREBUILT_IMAGE')),\n"
        "    boot_floppy_media_id TEXT REFERENCES media_pool(id),\n"
        "    install_cd_media_id TEXT REFERENCES media_pool(id),\n"
        "    unattended_answer_file TEXT\n"
        ");\n"
        "\n"
        "-- 4. Virtual Machines\n"
        "CREATE TABLE IF NOT EXISTS machines (\n"
        "    id TEXT PRIMARY KEY,\n"
        "    display_name TEXT NOT NULL,\n"
        "    archetype_id TEXT NOT NULL CHECK (archetype_id IN ('ARCH_XT_8088', 'ARCH_AT_286', 'ARCH_386DX', 'ARCH_486DX2', 'ARCH_PENTIUM_3DFX')),\n"
        "    archetype_tier INTEGER NOT NULL,\n"
        "    os_id TEXT REFERENCES os_distributions(id),\n"
        "    os_installed BOOLEAN NOT NULL DEFAULT 0,\n"
        "    boot_mode TEXT NOT NULL DEFAULT 'INTEGRATED_DOS'\n"
        "        CHECK (boot_mode IN ('INTEGRATED_DOS', 'REAL_HDD_BOOT')),\n"
        "    primary_hdd_path TEXT,\n"
        "    primary_hdd_chs TEXT,\n"
        "    custom_conf_overrides TEXT,\n"
        "    last_booted_at DATETIME,\n"
        "    created_at DATETIME NOT NULL DEFAULT CURRENT_TIMESTAMP\n"
        ");\n"
        "\n"
        "-- 5. Carousel Catalog Items\n"
        "CREATE TABLE IF NOT EXISTS catalog_items (\n"
        "    id TEXT PRIMARY KEY,\n"
        "    machine_id TEXT NOT NULL REFERENCES machines(id) ON DELETE CASCADE,\n"
        "    item_type TEXT NOT NULL CHECK (item_type IN ('GAME', 'APPLICATION')),\n"
        "    title TEXT NOT NULL,\n"
        "    developer TEXT,\n"
        "    release_year INTEGER,\n"
        "    source_origin TEXT NOT NULL DEFAULT 'SCANNED'\n"
        "        CHECK (source_origin IN ('SCANNED', 'GOG_IMPORT', 'STEAM_IMPORT', 'MANUAL')),\n"
        "    launch_mechanism TEXT NOT NULL DEFAULT 'INTEGRATED_AUTOEXEC' CHECK (launch_mechanism IN ('INTEGRATED_AUTOEXEC', 'DOS_AUTOEXEC_INJECT', 'WIN3X_PROGMAN_HOOK', 'WIN9X_RUNONCE_HOOK')),\n"
        "    host_container_dir TEXT,\n"
        "    guest_working_dir TEXT NOT NULL,\n"
        "    guest_executable TEXT NOT NULL,\n"
        "    guest_arguments TEXT,\n"
        "    return_on_exit BOOLEAN NOT NULL DEFAULT 1,\n"
        "    icon_cache_path TEXT,\n"
        "    screenshot_cache_path TEXT,\n"
        "    executable_crc32 TEXT,\n"
        "    play_count INTEGER NOT NULL DEFAULT 0,\n"
        "    last_launched_at DATETIME,\n"
        "    is_favorite BOOLEAN NOT NULL DEFAULT 0\n"
        ");\n"
        "\n"
        "-- 6. Multi-Disk Session Caddy Bindings\n"
        "CREATE TABLE IF NOT EXISTS caddy_bindings (\n"
        "    id INTEGER PRIMARY KEY AUTOINCREMENT,\n"
        "    machine_id TEXT REFERENCES machines(id) ON DELETE CASCADE,\n"
        "    catalog_item_id TEXT REFERENCES catalog_items(id) ON DELETE CASCADE,\n"
        "    media_id TEXT NOT NULL REFERENCES media_pool(id) ON DELETE CASCADE,\n"
        "    target_drive TEXT NOT NULL CHECK (target_drive IN ('A', 'B', 'D', 'E')),\n"
        "    slot_order INTEGER NOT NULL DEFAULT 1,\n"
        "    CHECK (\n"
        "        (machine_id IS NOT NULL AND catalog_item_id IS NULL) OR\n"
        "        (machine_id IS NULL AND catalog_item_id IS NOT NULL)\n"
        "    )\n"
        ");\n"
        "\n"
        "-- 7. Software Signatures\n"
        "CREATE TABLE IF NOT EXISTS software_signatures (\n"
        "    exec_filename TEXT NOT NULL,\n"
        "    file_size_bytes INTEGER,\n"
        "    header_crc32 TEXT,\n"
        "    detected_title TEXT NOT NULL,\n"
        "    item_type TEXT NOT NULL CHECK (item_type IN ('GAME', 'APPLICATION', 'IGNORE_SYSTEM')),\n"
        "    recommended_archetype TEXT,\n"
        "    PRIMARY KEY (exec_filename, header_crc32)\n"
        ");\n"
        "\n"
        "-- Performance Indexes\n"
        "CREATE INDEX IF NOT EXISTS idx_catalog_type_fav ON catalog_items(item_type, is_favorite DESC, last_launched_at DESC);\n"
        "CREATE INDEX IF NOT EXISTS idx_catalog_machine ON catalog_items(machine_id);\n"
        "CREATE INDEX IF NOT EXISTS idx_caddy_item ON caddy_bindings(catalog_item_id, target_drive, slot_order);\n"
        "CREATE INDEX IF NOT EXISTS idx_caddy_machine ON caddy_bindings(machine_id, target_drive, slot_order);\n"
        "CREATE INDEX IF NOT EXISTS idx_media_usb ON media_pool(is_removable_usb);\n";

} // anonymous namespace

bool KioskDatabase::ReadUserVersionInternal(int& out_version) {
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, "PRAGMA user_version;", -1, &stmt, nullptr) != SQLITE_OK) return false;
    const bool ok = sqlite3_step(stmt) == SQLITE_ROW;
    if (ok) out_version = sqlite3_column_int(stmt, 0);
    sqlite3_finalize(stmt);
    return ok;
}

// Files from before versioning may lack media_pool.media_group; add it only when missing
bool KioskDatabase::EnsureMediaGroupColumnInternal() {
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, "PRAGMA table_info(media_pool);", -1, &stmt, nullptr) != SQLITE_OK) return false;
    bool found = false;
    int rc = SQLITE_ROW;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        const unsigned char* name = sqlite3_column_text(stmt, 1);
        if (name && std::strcmp(reinterpret_cast<const char*>(name), "media_group") == 0) found = true;
    }
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) return false;
    return found || ExecuteSqlInternal("ALTER TABLE media_pool ADD COLUMN media_group TEXT DEFAULT '';");
}

// Brings the schema to kSchemaVersion in one transaction, so a failure leaves the file as it
// was (SQLite DDL is transactional). BEGIN IMMEDIATE also serialises two processes opening the
// same file. A later schema change adds a step below, guarded by `version < N`, and raises
// kSchemaVersion. A file already current is not re-checked: a table dropped from it stays dropped.
// v2: kiosk_meta with a random catalog_id (the identity a Mode B journal names).
// v3: kiosk_publications, the receipts that settle a Mode B journal (see GetPublicationState).
namespace {
// 128 random bits as hex (hex only, so it is safe to splice into the migration SQL)
std::string NewCatalogId() {
    std::random_device rd;
    std::mt19937_64 gen((static_cast<uint64_t>(rd()) << 32) ^ rd());
    char buf[33];
    std::snprintf(buf, sizeof(buf), "%016llx%016llx", static_cast<unsigned long long>(gen()),
                  static_cast<unsigned long long>(gen()));
    return std::string(buf);
}
} // namespace

KioskDbFallback KioskDatabase::MigrateSchemaInternal() {
    if (!m_db) return KioskDbFallback::SCHEMA_FAILED;

    // Read first, outside a transaction: a current file needs no write lock, so it opens when it
    // is read-only, and in WAL mode without waiting for another process's writer
    int version = 0;
    if (!ReadUserVersionInternal(version)) return FailureFor(m_db);
    if (version > kSchemaVersion) {
        LOG_MSG("KIOSK: Database schema v%d is newer than this build's v%d; leaving it untouched", version, kSchemaVersion);
        return KioskDbFallback::NEWER_VERSION;
    }
    if (version == kSchemaVersion) {
        m_schema_version = kSchemaVersion;
        return KioskDbFallback::NONE;
    }

    if (!ExecuteSqlInternal("BEGIN IMMEDIATE;")) return FailureFor(m_db);

    // Read again under the lock: another process may have migrated the file meanwhile
    KioskDbFallback result = KioskDbFallback::NONE;
    if (!ReadUserVersionInternal(version)) {
        result = FailureFor(m_db);
    } else if (version > kSchemaVersion) {
        LOG_MSG("KIOSK: Database schema v%d is newer than this build's v%d; leaving it untouched", version, kSchemaVersion);
        result = KioskDbFallback::NEWER_VERSION;
    } else {
        bool ok = true;
        if (version < 1) {
            ok = ExecuteSqlInternal(kBaselineSchemaSql) && EnsureMediaGroupColumnInternal();
        }
        if (ok && version < 2) {
            const std::string meta_sql =
                "CREATE TABLE IF NOT EXISTS kiosk_meta (key TEXT PRIMARY KEY, value TEXT NOT NULL);"
                "INSERT OR IGNORE INTO kiosk_meta (key, value) VALUES ('catalog_id', '" + NewCatalogId() + "');";
            ok = ExecuteSqlInternal(meta_sql.c_str());
        }
        if (ok && version < 3) {
            // No foreign keys: a receipt outlives the item and machine it published
            ok = ExecuteSqlInternal(
                "CREATE TABLE IF NOT EXISTS kiosk_publications ("
                " tag TEXT PRIMARY KEY,"
                " state TEXT NOT NULL CHECK (state IN ('PENDING', 'PUBLISHED')),"
                " created_at DATETIME NOT NULL DEFAULT CURRENT_TIMESTAMP);");
        }
        if (ok && version != kSchemaVersion) {
            const std::string set_version = "PRAGMA user_version = " + std::to_string(kSchemaVersion) + ";";
            ok = ExecuteSqlInternal(set_version.c_str());
        }
        if (ok && !ExecuteSqlInternal("COMMIT;")) ok = false;
        if (!ok) result = FailureFor(m_db);
    }

    if (result != KioskDbFallback::NONE) {
        if (!sqlite3_get_autocommit(m_db)) ExecuteSqlInternal("ROLLBACK;");
        return result;
    }
    m_schema_version = kSchemaVersion;
    return KioskDbFallback::NONE;
}

bool KioskDatabase::SeedDefaultData() {
    if (!m_db) return false;

    // 1. Seed kiosk_config if not present
    sqlite3_stmt* check_stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, "SELECT COUNT(*) FROM kiosk_config WHERE id = 1;", -1, &check_stmt, nullptr) == SQLITE_OK) {
        if (sqlite3_step(check_stmt) == SQLITE_ROW && sqlite3_column_int(check_stmt, 0) == 0) {
            ExecuteSqlInternal(
                "INSERT OR IGNORE INTO kiosk_config (id, boot_timeout_sec, default_boot_action, overlay_hotkey, default_caddy_view, auto_mount_usb_docs, theme_name) "
                "VALUES (1, 30, 'DEFAULT_DOSBOX', 'F12+D', 'SKEUOMORPHIC', 1, 'crt_amber');"
            );
        }
        sqlite3_finalize(check_stmt);
    }

    // 2. Seed default os_distributions (INSERT OR IGNORE so existing DBs receive newly added distros)
    {
        const char* seed_os_sql =
            "INSERT OR IGNORE INTO os_distributions (id, display_name, os_family, min_archetype_tier, recommended_hdd_mb, filesystem_type, install_strategy) VALUES\n"
            "('PC_DOS_110', 'IBM Personal Computer DOS 1.10', 'MSDOS', 1, 10, 'FAT12', 'FLOPPY_SEQUENCE'),\n"
            "('MSDOS_330',  'Microsoft MS-DOS 3.30',           'MSDOS', 1, 20, 'FAT12', 'FLOPPY_SEQUENCE'),\n"
            "('MSDOS_500',  'Microsoft MS-DOS 5.00',           'MSDOS', 2, 40, 'FAT16', 'FLOPPY_SEQUENCE'),\n"
            "('MSDOS_622',  'Microsoft MS-DOS 6.22',           'MSDOS', 3, 250, 'FAT16', 'FLOPPY_SEQUENCE'),\n"
            "('FREEDOS_13', 'FreeDOS 1.3',                     'FREEDOS', 3, 500, 'FAT16', 'BOOTABLE_CD'),\n"
            "('WIN310',     'Microsoft Windows 3.1',           'WIN3X', 3, 250, 'FAT16', 'FLOPPY_SEQUENCE'),\n"
            "('WIN311_FWG', 'Windows for Workgroups 3.11',     'WIN3X', 3, 250, 'FAT16', 'FLOPPY_SEQUENCE'),\n"
            "('WIN95_OSR2', 'Microsoft Windows 95 OSR 2.5',    'WIN9X', 4, 1024, 'FAT32', 'WIN9X_CAB_PRECOPY'),\n"
            "('WIN98_SE',   'Microsoft Windows 98 Second Edition', 'WIN9X', 5, 2048, 'FAT32', 'WIN9X_CAB_PRECOPY');\n";
        ExecuteSqlInternal(seed_os_sql);
    }

    // 3. Seed starter software_signatures for known DOS utilities / extenders (idempotent)
    check_stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, "SELECT COUNT(*) FROM software_signatures;", -1, &check_stmt, nullptr) == SQLITE_OK) {
        if (sqlite3_step(check_stmt) == SQLITE_ROW && sqlite3_column_int(check_stmt, 0) == 0) {
            const char* seed_sig_sql =
                "INSERT OR IGNORE INTO software_signatures (exec_filename, file_size_bytes, header_crc32, detected_title, item_type, recommended_archetype) VALUES\n"
                "('DOS4GW.EXE',   0, '00000000', 'DOS/4GW Protected Mode Extender', 'IGNORE_SYSTEM', NULL),\n"
                "('DOS32A.EXE',   0, '00000000', 'DOS/32A Protected Mode Extender', 'IGNORE_SYSTEM', NULL),\n"
                "('CWSDPMI.EXE',  0, '00000000', 'CWSDPMI DPMI Server',             'IGNORE_SYSTEM', NULL),\n"
                "('UNIVBE.EXE',   0, '00000000', 'SciTech UniVBE Display Driver',   'IGNORE_SYSTEM', NULL),\n"
                "('SETSOUND.EXE', 0, '00000000', 'Miles Sound System Config',       'IGNORE_SYSTEM', NULL);\n";
            ExecuteSqlInternal(seed_sig_sql);
        }
        sqlite3_finalize(check_stmt);
    }

    return true;
}

// ----------------------------------------------------------------------------
// 1. Kiosk Configuration
// ----------------------------------------------------------------------------

bool KioskDatabase::GetConfig(KioskConfigRecord& out_config) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_db) return false;

    const char* sql = "SELECT id, boot_timeout_sec, default_boot_action, default_target_uuid, "
                      "overlay_hotkey, default_caddy_view, auto_mount_usb_docs, theme_name "
                      "FROM kiosk_config WHERE id = 1;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    bool found = false;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        out_config.id = sqlite3_column_int(stmt, 0);
        out_config.boot_timeout_sec = sqlite3_column_int(stmt, 1);
        out_config.default_boot_action = ColumnTextSafe(stmt, 2);
        out_config.default_target_uuid = ColumnTextSafe(stmt, 3);
        out_config.overlay_hotkey = ColumnTextSafe(stmt, 4);
        out_config.default_caddy_view = ColumnTextSafe(stmt, 5);
        out_config.auto_mount_usb_docs = sqlite3_column_int(stmt, 6) != 0;
        out_config.theme_name = ColumnTextSafe(stmt, 7);
        found = true;
    }
    sqlite3_finalize(stmt);
    return found;
}

bool KioskDatabase::UpdateConfig(const KioskConfigRecord& config) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_db || TxLostInternal()) return false;

    const char* sql = "INSERT OR REPLACE INTO kiosk_config (id, boot_timeout_sec, default_boot_action, "
                      "default_target_uuid, overlay_hotkey, default_caddy_view, auto_mount_usb_docs, theme_name) "
                      "VALUES (1, ?, ?, ?, ?, ?, ?, ?);";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    sqlite3_bind_int(stmt, 1, config.boot_timeout_sec);
    sqlite3_bind_text(stmt, 2, config.default_boot_action.c_str(), -1, SQLITE_TRANSIENT);
    BindTextOrNull(stmt, 3, config.default_target_uuid);
    sqlite3_bind_text(stmt, 4, config.overlay_hotkey.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 5, config.default_caddy_view.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 6, config.auto_mount_usb_docs ? 1 : 0);
    sqlite3_bind_text(stmt, 7, config.theme_name.c_str(), -1, SQLITE_TRANSIENT);

    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc == SQLITE_DONE) {
        if (m_tx_depth > 0) m_tx_config_written = true; // A rollback must announce it again
        NotifyChanged(/*config_changed=*/true);
        return true;
    }
    return false;
}

// ----------------------------------------------------------------------------
// 2. Virtual Machines
// ----------------------------------------------------------------------------

std::vector<MachineRecord> KioskDatabase::GetAllMachines() {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    std::vector<MachineRecord> list;
    if (!m_db) return list;

    const char* sql = "SELECT id, display_name, archetype_id, archetype_tier, os_id, "
                      "os_installed, boot_mode, primary_hdd_path, primary_hdd_chs, "
                      "custom_conf_overrides, last_booted_at, created_at FROM machines ORDER BY display_name ASC;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK) return list;

    while (sqlite3_step(stmt) == SQLITE_ROW) {
        MachineRecord m;
        m.id = ColumnTextSafe(stmt, 0);
        m.display_name = ColumnTextSafe(stmt, 1);
        m.archetype_id = ColumnTextSafe(stmt, 2);
        m.archetype_tier = sqlite3_column_int(stmt, 3);
        m.os_id = ColumnTextSafe(stmt, 4);
        m.os_installed = sqlite3_column_int(stmt, 5) != 0;
        m.boot_mode = ColumnBootMode(stmt, 6);
        m.primary_hdd_path = ColumnTextSafe(stmt, 7);
        m.primary_hdd_chs = ColumnTextSafe(stmt, 8);
        m.custom_conf_overrides = ColumnTextSafe(stmt, 9);
        m.last_booted_at = ColumnTextSafe(stmt, 10);
        m.created_at = ColumnTextSafe(stmt, 11);
        list.push_back(m);
    }
    sqlite3_finalize(stmt);
    return list;
}

bool KioskDatabase::RecordPublicationIntent(const std::string& tag) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    // Must be committed (durable) when this returns, before the disk commit is prepared: inside
    // an outer transaction it would not be, and a crash would leave a journal no receipt names
    if (!m_db || TxLostInternal() || tag.empty() || m_tx_depth > 0 || !sqlite3_get_autocommit(m_db)) return false;
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, "INSERT INTO kiosk_publications (tag, state) VALUES (?, 'PENDING');", -1, &stmt,
                           nullptr) != SQLITE_OK) {
        return false;
    }
    const bool bound = sqlite3_bind_text(stmt, 1, tag.c_str(), -1, SQLITE_TRANSIENT) == SQLITE_OK;
    const int rc = bound ? sqlite3_step(stmt) : SQLITE_MISUSE;
    sqlite3_finalize(stmt);
    return rc == SQLITE_DONE;
}

bool KioskDatabase::MarkPublicationPublished(const std::string& tag) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_db || TxLostInternal() || tag.empty()) return false;
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, "UPDATE kiosk_publications SET state = 'PUBLISHED' WHERE tag = ? AND state = 'PENDING';",
                           -1, &stmt, nullptr) != SQLITE_OK) {
        return false;
    }
    const bool bound = sqlite3_bind_text(stmt, 1, tag.c_str(), -1, SQLITE_TRANSIENT) == SQLITE_OK;
    const int rc = bound ? sqlite3_step(stmt) : SQLITE_MISUSE;
    sqlite3_finalize(stmt);
    return rc == SQLITE_DONE && sqlite3_changes(m_db) == 1;
}

// For callers that act on the answer outside the database (the Mode B disk commit). Fails,
// rather than answering, while the connection is inside a transaction: its uncommitted rows are
// not an answer (e.g. a ROLLBACK that failed left one open). A failed bind is a failure too: an
// unbound tag would match nothing and read as "no receipt".
bool KioskDatabase::GetPublicationState(const std::string& tag, PublicationState& out_state) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    out_state = PublicationState::NONE;
    if (!m_db || tag.empty() || m_tx_depth > 0 || !sqlite3_get_autocommit(m_db)) return false;
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, "SELECT state FROM kiosk_publications WHERE tag = ?;", -1, &stmt, nullptr) != SQLITE_OK) {
        return false;
    }
    if (sqlite3_bind_text(stmt, 1, tag.c_str(), -1, SQLITE_TRANSIENT) != SQLITE_OK) {
        sqlite3_finalize(stmt);
        return false;
    }
    const int rc = sqlite3_step(stmt);
    bool ok = rc == SQLITE_DONE;
    if (rc == SQLITE_ROW) {
        const unsigned char* v = sqlite3_column_text(stmt, 0);
        const std::string state = v ? reinterpret_cast<const char*>(v) : "";
        if (state == "PUBLISHED") { out_state = PublicationState::PUBLISHED; ok = true; }
        else if (state == "PENDING") { out_state = PublicationState::PENDING; ok = true; }
    }
    sqlite3_finalize(stmt);
    return ok;
}

bool KioskDatabase::GetMachine(const std::string& id, MachineRecord& out_machine) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_db || id.empty()) return false;

    const char* sql = "SELECT id, display_name, archetype_id, archetype_tier, os_id, "
                      "os_installed, boot_mode, primary_hdd_path, primary_hdd_chs, "
                      "custom_conf_overrides, last_booted_at, created_at FROM machines WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    sqlite3_bind_text(stmt, 1, id.c_str(), -1, SQLITE_TRANSIENT);
    bool found = false;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        out_machine.id = ColumnTextSafe(stmt, 0);
        out_machine.display_name = ColumnTextSafe(stmt, 1);
        out_machine.archetype_id = ColumnTextSafe(stmt, 2);
        out_machine.archetype_tier = sqlite3_column_int(stmt, 3);
        out_machine.os_id = ColumnTextSafe(stmt, 4);
        out_machine.os_installed = sqlite3_column_int(stmt, 5) != 0;
        out_machine.boot_mode = ColumnBootMode(stmt, 6);
        out_machine.primary_hdd_path = ColumnTextSafe(stmt, 7);
        out_machine.primary_hdd_chs = ColumnTextSafe(stmt, 8);
        out_machine.custom_conf_overrides = ColumnTextSafe(stmt, 9);
        out_machine.last_booted_at = ColumnTextSafe(stmt, 10);
        out_machine.created_at = ColumnTextSafe(stmt, 11);
        found = true;
    }
    sqlite3_finalize(stmt);
    return found;
}

bool KioskDatabase::InsertMachine(const MachineRecord& machine) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_db || TxLostInternal() || machine.id.empty()) return false;

    const char* sql = "INSERT INTO machines (id, display_name, archetype_id, archetype_tier, os_id, "
                      "os_installed, boot_mode, primary_hdd_path, primary_hdd_chs, custom_conf_overrides) "
                      "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?);";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    sqlite3_bind_text(stmt, 1, machine.id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, machine.display_name.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, machine.archetype_id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 4, machine.archetype_tier);
    BindTextOrNull(stmt, 5, machine.os_id);
    sqlite3_bind_int(stmt, 6, machine.os_installed ? 1 : 0);
    sqlite3_bind_text(stmt, 7, BootModeToString(machine.boot_mode), -1, SQLITE_TRANSIENT);
    BindTextOrNull(stmt, 8, machine.primary_hdd_path);
    BindTextOrNull(stmt, 9, machine.primary_hdd_chs);
    BindTextOrNull(stmt, 10, machine.custom_conf_overrides);

    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc == SQLITE_DONE) { NotifyChanged(); return true; }
    return false;
}

bool KioskDatabase::InsertMachineWithBindings(
    const MachineRecord& machine,
    const std::vector<CaddyBindingRecord>& bindings
) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_db || machine.id.empty()) return false;

    const uint64_t epoch = m_epoch;
    const int depth = BeginInternal(); // A savepoint when called inside a Transaction
    if (depth == 0) {
        return false;
    }

    bool ok = true;
    {
        const char* sql = "INSERT INTO machines (id, display_name, archetype_id, archetype_tier, os_id, "
                          "os_installed, boot_mode, primary_hdd_path, primary_hdd_chs, custom_conf_overrides) "
                          "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?);";
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK) {
            ok = false;
        } else {
            sqlite3_bind_text(stmt, 1, machine.id.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 2, machine.display_name.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 3, machine.archetype_id.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(stmt, 4, machine.archetype_tier);
            BindTextOrNull(stmt, 5, machine.os_id);
            sqlite3_bind_int(stmt, 6, machine.os_installed ? 1 : 0);
            sqlite3_bind_text(stmt, 7, BootModeToString(machine.boot_mode), -1, SQLITE_TRANSIENT);
            BindTextOrNull(stmt, 8, machine.primary_hdd_path);
            BindTextOrNull(stmt, 9, machine.primary_hdd_chs);
            BindTextOrNull(stmt, 10, machine.custom_conf_overrides);
            if (sqlite3_step(stmt) != SQLITE_DONE) {
                ok = false;
            }
            sqlite3_finalize(stmt);
        }
    }

    if (ok) {
        const char* bsql = "INSERT INTO caddy_bindings (machine_id, catalog_item_id, media_id, target_drive, slot_order) "
                           "VALUES (?, NULL, ?, ?, ?);";
        for (size_t i = 0; i < bindings.size(); ++i) {
            sqlite3_stmt* bstmt = nullptr;
            if (sqlite3_prepare_v2(m_db, bsql, -1, &bstmt, nullptr) != SQLITE_OK) {
                ok = false;
                break;
            }
            sqlite3_bind_text(bstmt, 1, machine.id.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(bstmt, 2, bindings[i].media_id.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(bstmt, 3, bindings[i].target_drive.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(bstmt, 4, bindings[i].slot_order);
            if (sqlite3_step(bstmt) != SQLITE_DONE) {
                ok = false;
            }
            sqlite3_finalize(bstmt);
            if (!ok) break;
        }
    }

    if (EndInternal(depth, epoch, ok)) {
        NotifyChanged();
        return true;
    }
    return false;
}

bool KioskDatabase::UpdateMachine(const MachineRecord& machine) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_db || TxLostInternal() || machine.id.empty()) return false;

    const char* sql = "UPDATE machines SET display_name = ?, archetype_id = ?, archetype_tier = ?, "
                      "os_id = ?, os_installed = ?, boot_mode = ?, primary_hdd_path = ?, primary_hdd_chs = ?, "
                      "custom_conf_overrides = ?, last_booted_at = ? WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    sqlite3_bind_text(stmt, 1, machine.display_name.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, machine.archetype_id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 3, machine.archetype_tier);
    BindTextOrNull(stmt, 4, machine.os_id);
    sqlite3_bind_int(stmt, 5, machine.os_installed ? 1 : 0);
    sqlite3_bind_text(stmt, 6, BootModeToString(machine.boot_mode), -1, SQLITE_TRANSIENT);
    BindTextOrNull(stmt, 7, machine.primary_hdd_path);
    BindTextOrNull(stmt, 8, machine.primary_hdd_chs);
    BindTextOrNull(stmt, 9, machine.custom_conf_overrides);
    BindTextOrNull(stmt, 10, machine.last_booted_at);
    sqlite3_bind_text(stmt, 11, machine.id.c_str(), -1, SQLITE_TRANSIENT);

    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc == SQLITE_DONE) { NotifyChanged(); return true; }
    return false;
}

bool KioskDatabase::DeleteMachine(const std::string& id) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_db || TxLostInternal() || id.empty()) return false;

    const char* sql = "DELETE FROM machines WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    sqlite3_bind_text(stmt, 1, id.c_str(), -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc == SQLITE_DONE) { NotifyChanged(); return true; }
    return false;
}


// ----------------------------------------------------------------------------
// 3. Carousel Catalog Items (Games & Applications)
// ----------------------------------------------------------------------------

std::vector<CatalogItemRecord> KioskDatabase::GetAllCatalogItems() {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    std::vector<CatalogItemRecord> list;
    if (!m_db) return list;

    const char* sql = "SELECT id, machine_id, item_type, title, developer, release_year, "
                      "source_origin, launch_mechanism, host_container_dir, guest_working_dir, "
                      "guest_executable, guest_arguments, return_on_exit, icon_cache_path, "
                      "screenshot_cache_path, executable_crc32, play_count, last_launched_at, "
                      "is_favorite FROM catalog_items ORDER BY is_favorite DESC, title ASC;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK) return list;

    while (sqlite3_step(stmt) == SQLITE_ROW) {
        CatalogItemRecord it;
        it.id = ColumnTextSafe(stmt, 0);
        it.machine_id = ColumnTextSafe(stmt, 1);
        it.item_type = ColumnTextSafe(stmt, 2);
        it.title = ColumnTextSafe(stmt, 3);
        it.developer = ColumnTextSafe(stmt, 4);
        it.release_year = sqlite3_column_int(stmt, 5);
        it.source_origin = ColumnTextSafe(stmt, 6);
        it.launch_mechanism = ColumnLaunchMechanism(stmt, 7);
        it.host_container_dir = ColumnTextSafe(stmt, 8);
        it.guest_working_dir = ColumnTextSafe(stmt, 9);
        it.guest_executable = ColumnTextSafe(stmt, 10);
        it.guest_arguments = ColumnTextSafe(stmt, 11);
        it.return_on_exit = sqlite3_column_int(stmt, 12) != 0;
        it.icon_cache_path = ColumnTextSafe(stmt, 13);
        it.screenshot_cache_path = ColumnTextSafe(stmt, 14);
        it.executable_crc32 = ColumnTextSafe(stmt, 15);
        it.play_count = sqlite3_column_int(stmt, 16);
        it.last_launched_at = ColumnTextSafe(stmt, 17);
        it.is_favorite = sqlite3_column_int(stmt, 18) != 0;
        list.push_back(it);
    }
    sqlite3_finalize(stmt);
    return list;
}

std::vector<CatalogItemRecord> KioskDatabase::GetItemsByType(const std::string& item_type) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    std::vector<CatalogItemRecord> list;
    if (!m_db) return list;

    const char* sql = "SELECT id, machine_id, item_type, title, developer, release_year, "
                      "source_origin, launch_mechanism, host_container_dir, guest_working_dir, "
                      "guest_executable, guest_arguments, return_on_exit, icon_cache_path, "
                      "screenshot_cache_path, executable_crc32, play_count, last_launched_at, "
                      "is_favorite FROM catalog_items WHERE item_type = ? "
                      "ORDER BY is_favorite DESC, last_launched_at DESC, title ASC;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK) return list;

    sqlite3_bind_text(stmt, 1, item_type.c_str(), -1, SQLITE_TRANSIENT);
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        CatalogItemRecord it;
        it.id = ColumnTextSafe(stmt, 0);
        it.machine_id = ColumnTextSafe(stmt, 1);
        it.item_type = ColumnTextSafe(stmt, 2);
        it.title = ColumnTextSafe(stmt, 3);
        it.developer = ColumnTextSafe(stmt, 4);
        it.release_year = sqlite3_column_int(stmt, 5);
        it.source_origin = ColumnTextSafe(stmt, 6);
        it.launch_mechanism = ColumnLaunchMechanism(stmt, 7);
        it.host_container_dir = ColumnTextSafe(stmt, 8);
        it.guest_working_dir = ColumnTextSafe(stmt, 9);
        it.guest_executable = ColumnTextSafe(stmt, 10);
        it.guest_arguments = ColumnTextSafe(stmt, 11);
        it.return_on_exit = sqlite3_column_int(stmt, 12) != 0;
        it.icon_cache_path = ColumnTextSafe(stmt, 13);
        it.screenshot_cache_path = ColumnTextSafe(stmt, 14);
        it.executable_crc32 = ColumnTextSafe(stmt, 15);
        it.play_count = sqlite3_column_int(stmt, 16);
        it.last_launched_at = ColumnTextSafe(stmt, 17);
        it.is_favorite = sqlite3_column_int(stmt, 18) != 0;
        list.push_back(it);
    }
    sqlite3_finalize(stmt);
    return list;
}

bool KioskDatabase::GetItem(const std::string& id, CatalogItemRecord& out_item) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_db || id.empty()) return false;

    const char* sql = "SELECT id, machine_id, item_type, title, developer, release_year, "
                      "source_origin, launch_mechanism, host_container_dir, guest_working_dir, "
                      "guest_executable, guest_arguments, return_on_exit, icon_cache_path, "
                      "screenshot_cache_path, executable_crc32, play_count, last_launched_at, "
                      "is_favorite FROM catalog_items WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    sqlite3_bind_text(stmt, 1, id.c_str(), -1, SQLITE_TRANSIENT);
    bool found = false;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        out_item.id = ColumnTextSafe(stmt, 0);
        out_item.machine_id = ColumnTextSafe(stmt, 1);
        out_item.item_type = ColumnTextSafe(stmt, 2);
        out_item.title = ColumnTextSafe(stmt, 3);
        out_item.developer = ColumnTextSafe(stmt, 4);
        out_item.release_year = sqlite3_column_int(stmt, 5);
        out_item.source_origin = ColumnTextSafe(stmt, 6);
        out_item.launch_mechanism = ColumnLaunchMechanism(stmt, 7);
        out_item.host_container_dir = ColumnTextSafe(stmt, 8);
        out_item.guest_working_dir = ColumnTextSafe(stmt, 9);
        out_item.guest_executable = ColumnTextSafe(stmt, 10);
        out_item.guest_arguments = ColumnTextSafe(stmt, 11);
        out_item.return_on_exit = sqlite3_column_int(stmt, 12) != 0;
        out_item.icon_cache_path = ColumnTextSafe(stmt, 13);
        out_item.screenshot_cache_path = ColumnTextSafe(stmt, 14);
        out_item.executable_crc32 = ColumnTextSafe(stmt, 15);
        out_item.play_count = sqlite3_column_int(stmt, 16);
        out_item.last_launched_at = ColumnTextSafe(stmt, 17);
        out_item.is_favorite = sqlite3_column_int(stmt, 18) != 0;
        found = true;
    }
    sqlite3_finalize(stmt);
    return found;
}

bool KioskDatabase::GetItemsForMachine(const std::string& machine_id, std::vector<CatalogItemRecord>& out_items) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    out_items.clear();
    if (!m_db || machine_id.empty()) return false;

    const char* sql = "SELECT id, machine_id, item_type, title, developer, release_year, "
                      "source_origin, launch_mechanism, host_container_dir, guest_working_dir, "
                      "guest_executable, guest_arguments, return_on_exit, icon_cache_path, "
                      "screenshot_cache_path, executable_crc32, play_count, last_launched_at, "
                      "is_favorite FROM catalog_items WHERE machine_id = ? ORDER BY title ASC;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    sqlite3_bind_text(stmt, 1, machine_id.c_str(), -1, SQLITE_TRANSIENT);
    int rc = SQLITE_OK;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        CatalogItemRecord it;
        it.id = ColumnTextSafe(stmt, 0);
        it.machine_id = ColumnTextSafe(stmt, 1);
        it.item_type = ColumnTextSafe(stmt, 2);
        it.title = ColumnTextSafe(stmt, 3);
        it.developer = ColumnTextSafe(stmt, 4);
        it.release_year = sqlite3_column_int(stmt, 5);
        it.source_origin = ColumnTextSafe(stmt, 6);
        it.launch_mechanism = ColumnLaunchMechanism(stmt, 7);
        it.host_container_dir = ColumnTextSafe(stmt, 8);
        it.guest_working_dir = ColumnTextSafe(stmt, 9);
        it.guest_executable = ColumnTextSafe(stmt, 10);
        it.guest_arguments = ColumnTextSafe(stmt, 11);
        it.return_on_exit = sqlite3_column_int(stmt, 12) != 0;
        it.icon_cache_path = ColumnTextSafe(stmt, 13);
        it.screenshot_cache_path = ColumnTextSafe(stmt, 14);
        it.executable_crc32 = ColumnTextSafe(stmt, 15);
        it.play_count = sqlite3_column_int(stmt, 16);
        it.last_launched_at = ColumnTextSafe(stmt, 17);
        it.is_favorite = sqlite3_column_int(stmt, 18) != 0;
        out_items.push_back(it);
    }
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        out_items.clear();
        return false;
    }
    return true;
}

std::vector<CatalogItemRecord> KioskDatabase::GetItemsForMachine(const std::string& machine_id) {
    std::vector<CatalogItemRecord> list;
    GetItemsForMachine(machine_id, list);
    return list;
}

bool KioskDatabase::InsertCatalogItem(const CatalogItemRecord& item) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_db || TxLostInternal() || item.id.empty() || item.machine_id.empty()) return false;

    const char* sql = "INSERT INTO catalog_items (id, machine_id, item_type, title, developer, release_year, "
                      "source_origin, launch_mechanism, host_container_dir, guest_working_dir, guest_executable, "
                      "guest_arguments, return_on_exit, icon_cache_path, screenshot_cache_path, executable_crc32, "
                      "play_count, is_favorite) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    sqlite3_bind_text(stmt, 1, item.id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, item.machine_id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, item.item_type.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 4, item.title.c_str(), -1, SQLITE_TRANSIENT);
    BindTextOrNull(stmt, 5, item.developer);
    sqlite3_bind_int(stmt, 6, item.release_year);
    sqlite3_bind_text(stmt, 7, item.source_origin.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 8, LaunchMechanismToString(item.launch_mechanism), -1, SQLITE_TRANSIENT);
    BindTextOrNull(stmt, 9, item.host_container_dir);
    sqlite3_bind_text(stmt, 10, item.guest_working_dir.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 11, item.guest_executable.c_str(), -1, SQLITE_TRANSIENT);
    BindTextOrNull(stmt, 12, item.guest_arguments);
    sqlite3_bind_int(stmt, 13, item.return_on_exit ? 1 : 0);
    BindTextOrNull(stmt, 14, item.icon_cache_path);
    BindTextOrNull(stmt, 15, item.screenshot_cache_path);
    BindTextOrNull(stmt, 16, item.executable_crc32);
    sqlite3_bind_int(stmt, 17, item.play_count);
    sqlite3_bind_int(stmt, 18, item.is_favorite ? 1 : 0);

    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc == SQLITE_DONE) { NotifyChanged(); return true; }
    return false;
}

bool KioskDatabase::UpdateCatalogItem(const CatalogItemRecord& item) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_db || TxLostInternal() || item.id.empty()) return false;

    const char* sql = "UPDATE catalog_items SET machine_id = ?, item_type = ?, title = ?, developer = ?, "
                      "release_year = ?, source_origin = ?, launch_mechanism = ?, host_container_dir = ?, "
                      "guest_working_dir = ?, guest_executable = ?, guest_arguments = ?, return_on_exit = ?, "
                      "icon_cache_path = ?, screenshot_cache_path = ?, executable_crc32 = ?, play_count = ?, "
                      "last_launched_at = ?, is_favorite = ? WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    sqlite3_bind_text(stmt, 1, item.machine_id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, item.item_type.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, item.title.c_str(), -1, SQLITE_TRANSIENT);
    BindTextOrNull(stmt, 4, item.developer);
    sqlite3_bind_int(stmt, 5, item.release_year);
    sqlite3_bind_text(stmt, 6, item.source_origin.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 7, LaunchMechanismToString(item.launch_mechanism), -1, SQLITE_TRANSIENT);
    BindTextOrNull(stmt, 8, item.host_container_dir);
    sqlite3_bind_text(stmt, 9, item.guest_working_dir.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 10, item.guest_executable.c_str(), -1, SQLITE_TRANSIENT);
    BindTextOrNull(stmt, 11, item.guest_arguments);
    sqlite3_bind_int(stmt, 12, item.return_on_exit ? 1 : 0);
    BindTextOrNull(stmt, 13, item.icon_cache_path);
    BindTextOrNull(stmt, 14, item.screenshot_cache_path);
    BindTextOrNull(stmt, 15, item.executable_crc32);
    sqlite3_bind_int(stmt, 16, item.play_count);
    BindTextOrNull(stmt, 17, item.last_launched_at);
    sqlite3_bind_int(stmt, 18, item.is_favorite ? 1 : 0);
    sqlite3_bind_text(stmt, 19, item.id.c_str(), -1, SQLITE_TRANSIENT);

    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc == SQLITE_DONE) { NotifyChanged(); return true; }
    return false;
}

bool KioskDatabase::DeleteCatalogItem(const std::string& id) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_db || TxLostInternal() || id.empty()) return false;

    const char* sql = "DELETE FROM catalog_items WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    sqlite3_bind_text(stmt, 1, id.c_str(), -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc == SQLITE_DONE) { NotifyChanged(); return true; }
    return false;
}


bool KioskDatabase::IncrementPlayCount(const std::string& id) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_db || TxLostInternal() || id.empty()) return false;

    const char* sql = "UPDATE catalog_items SET play_count = play_count + 1, last_launched_at = CURRENT_TIMESTAMP WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    sqlite3_bind_text(stmt, 1, id.c_str(), -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc == SQLITE_DONE) { NotifyChanged(); return true; }
    return false;
}


// ----------------------------------------------------------------------------
// 4. Global Media Pool
// ----------------------------------------------------------------------------

std::vector<MediaPoolRecord> KioskDatabase::GetAllMedia() {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    std::vector<MediaPoolRecord> list;
    if (!m_db) return list;

    const char* sql = "SELECT id, file_path, file_sha1, media_type, physical_style, "
                      "volume_label, label_title, label_subtitle, label_font_style, "
                      "has_redbook_audio, is_write_protected, is_removable_usb, created_at, media_group "
                      "FROM media_pool ORDER BY COALESCE(media_group, '') ASC, label_title ASC;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK) return list;

    while (sqlite3_step(stmt) == SQLITE_ROW) {
        MediaPoolRecord m;
        m.id = ColumnTextSafe(stmt, 0);
        m.file_path = ColumnTextSafe(stmt, 1);
        m.file_sha1 = ColumnTextSafe(stmt, 2);
        m.media_type = ColumnTextSafe(stmt, 3);
        m.physical_style = ColumnTextSafe(stmt, 4);
        m.volume_label = ColumnTextSafe(stmt, 5);
        m.label_title = ColumnTextSafe(stmt, 6);
        m.label_subtitle = ColumnTextSafe(stmt, 7);
        m.label_font_style = ColumnTextSafe(stmt, 8);
        m.has_redbook_audio = sqlite3_column_int(stmt, 9) != 0;
        m.is_write_protected = sqlite3_column_int(stmt, 10) != 0;
        m.is_removable_usb = sqlite3_column_int(stmt, 11) != 0;
        m.created_at = ColumnTextSafe(stmt, 12);
        m.media_group = ColumnTextSafe(stmt, 13);
        list.push_back(m);
    }
    sqlite3_finalize(stmt);
    return list;
}

bool KioskDatabase::GetMedia(const std::string& id, MediaPoolRecord& out_media) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_db || id.empty()) return false;

    const char* sql = "SELECT id, file_path, file_sha1, media_type, physical_style, "
                      "volume_label, label_title, label_subtitle, label_font_style, "
                      "has_redbook_audio, is_write_protected, is_removable_usb, created_at, media_group "
                      "FROM media_pool WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    sqlite3_bind_text(stmt, 1, id.c_str(), -1, SQLITE_TRANSIENT);
    bool found = false;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        out_media.id = ColumnTextSafe(stmt, 0);
        out_media.file_path = ColumnTextSafe(stmt, 1);
        out_media.file_sha1 = ColumnTextSafe(stmt, 2);
        out_media.media_type = ColumnTextSafe(stmt, 3);
        out_media.physical_style = ColumnTextSafe(stmt, 4);
        out_media.volume_label = ColumnTextSafe(stmt, 5);
        out_media.label_title = ColumnTextSafe(stmt, 6);
        out_media.label_subtitle = ColumnTextSafe(stmt, 7);
        out_media.label_font_style = ColumnTextSafe(stmt, 8);
        out_media.has_redbook_audio = sqlite3_column_int(stmt, 9) != 0;
        out_media.is_write_protected = sqlite3_column_int(stmt, 10) != 0;
        out_media.is_removable_usb = sqlite3_column_int(stmt, 11) != 0;
        out_media.created_at = ColumnTextSafe(stmt, 12);
        out_media.media_group = ColumnTextSafe(stmt, 13);
        found = true;
    }
    sqlite3_finalize(stmt);
    return found;
}

bool KioskDatabase::GetMediaByPath(const std::string& file_path, MediaPoolRecord& out_media) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_db || file_path.empty()) return false;

    const char* sql = "SELECT id, file_path, file_sha1, media_type, physical_style, "
                      "volume_label, label_title, label_subtitle, label_font_style, "
                      "has_redbook_audio, is_write_protected, is_removable_usb, created_at, media_group "
                      "FROM media_pool WHERE file_path = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    sqlite3_bind_text(stmt, 1, file_path.c_str(), -1, SQLITE_TRANSIENT);
    bool found = false;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        out_media.id = ColumnTextSafe(stmt, 0);
        out_media.file_path = ColumnTextSafe(stmt, 1);
        out_media.file_sha1 = ColumnTextSafe(stmt, 2);
        out_media.media_type = ColumnTextSafe(stmt, 3);
        out_media.physical_style = ColumnTextSafe(stmt, 4);
        out_media.volume_label = ColumnTextSafe(stmt, 5);
        out_media.label_title = ColumnTextSafe(stmt, 6);
        out_media.label_subtitle = ColumnTextSafe(stmt, 7);
        out_media.label_font_style = ColumnTextSafe(stmt, 8);
        out_media.has_redbook_audio = sqlite3_column_int(stmt, 9) != 0;
        out_media.is_write_protected = sqlite3_column_int(stmt, 10) != 0;
        out_media.is_removable_usb = sqlite3_column_int(stmt, 11) != 0;
        out_media.created_at = ColumnTextSafe(stmt, 12);
        out_media.media_group = ColumnTextSafe(stmt, 13);
        found = true;
    }
    sqlite3_finalize(stmt);
    return found;
}

bool KioskDatabase::InsertMedia(const MediaPoolRecord& media) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_db || TxLostInternal() || media.id.empty() || media.file_path.empty()) return false;

    const char* sql = "INSERT INTO media_pool (id, file_path, file_sha1, media_type, physical_style, "
                      "volume_label, label_title, label_subtitle, label_font_style, has_redbook_audio, "
                      "is_write_protected, is_removable_usb, media_group) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    sqlite3_bind_text(stmt, 1, media.id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, media.file_path.c_str(), -1, SQLITE_TRANSIENT);
    BindTextOrNull(stmt, 3, media.file_sha1);
    sqlite3_bind_text(stmt, 4, media.media_type.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 5, media.physical_style.empty() ? "BEIGE_35" : media.physical_style.c_str(), -1, SQLITE_TRANSIENT);
    BindTextOrNull(stmt, 6, media.volume_label);
    sqlite3_bind_text(stmt, 7, media.label_title.c_str(), -1, SQLITE_TRANSIENT);
    BindTextOrNull(stmt, 8, media.label_subtitle);
    sqlite3_bind_text(stmt, 9, media.label_font_style.empty() ? "DOT_MATRIX" : media.label_font_style.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 10, media.has_redbook_audio ? 1 : 0);
    sqlite3_bind_int(stmt, 11, media.is_write_protected ? 1 : 0);
    sqlite3_bind_int(stmt, 12, media.is_removable_usb ? 1 : 0);
    sqlite3_bind_text(stmt, 13, media.media_group.c_str(), -1, SQLITE_TRANSIENT);

    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc == SQLITE_DONE) { NotifyChanged(); return true; }
    return false;
}

bool KioskDatabase::UpdateMedia(const MediaPoolRecord& media) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_db || TxLostInternal() || media.id.empty()) return false;

    const char* sql = "UPDATE media_pool SET file_path = ?, file_sha1 = ?, media_type = ?, "
                      "physical_style = ?, volume_label = ?, label_title = ?, label_subtitle = ?, "
                      "label_font_style = ?, has_redbook_audio = ?, is_write_protected = ?, "
                      "is_removable_usb = ?, media_group = ? WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    sqlite3_bind_text(stmt, 1, media.file_path.c_str(), -1, SQLITE_TRANSIENT);
    BindTextOrNull(stmt, 2, media.file_sha1);
    sqlite3_bind_text(stmt, 3, media.media_type.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 4, media.physical_style.empty() ? "BEIGE_35" : media.physical_style.c_str(), -1, SQLITE_TRANSIENT);
    BindTextOrNull(stmt, 5, media.volume_label);
    sqlite3_bind_text(stmt, 6, media.label_title.c_str(), -1, SQLITE_TRANSIENT);
    BindTextOrNull(stmt, 7, media.label_subtitle);
    sqlite3_bind_text(stmt, 8, media.label_font_style.empty() ? "DOT_MATRIX" : media.label_font_style.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 9, media.has_redbook_audio ? 1 : 0);
    sqlite3_bind_int(stmt, 10, media.is_write_protected ? 1 : 0);
    sqlite3_bind_int(stmt, 11, media.is_removable_usb ? 1 : 0);
    sqlite3_bind_text(stmt, 12, media.media_group.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 13, media.id.c_str(), -1, SQLITE_TRANSIENT);

    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc == SQLITE_DONE) { NotifyChanged(); return true; }
    return false;
}

bool KioskDatabase::DeleteMedia(const std::string& id) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_db || TxLostInternal() || id.empty()) return false;

    const char* sql = "DELETE FROM media_pool WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    sqlite3_bind_text(stmt, 1, id.c_str(), -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc == SQLITE_DONE) { NotifyChanged(); return true; }
    return false;
}


bool KioskDatabase::RenameMediaGroup(const std::string& old_group, const std::string& new_group) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_db || TxLostInternal()) return false;

    const char* sql = "UPDATE media_pool SET media_group = ? WHERE COALESCE(media_group, '') = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    sqlite3_bind_text(stmt, 1, new_group.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, old_group.c_str(), -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc == SQLITE_DONE) {
        NotifyChanged();
        return true;
    }
    return false;
}

bool KioskDatabase::AssignMediaGroupBatch(const std::vector<std::string>& media_ids, const std::string& new_group) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_db || media_ids.empty()) return false;

    const uint64_t epoch = m_epoch;
    const int depth = BeginInternal();
    if (depth == 0) return false;
    const char* sql = "UPDATE media_pool SET media_group = ? WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        EndInternal(depth, epoch, false);
        return false;
    }

    bool all_ok = true;
    for (size_t i = 0; i < media_ids.size(); ++i) {
        sqlite3_reset(stmt);
        sqlite3_clear_bindings(stmt);
        sqlite3_bind_text(stmt, 1, new_group.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 2, media_ids[i].c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(stmt) != SQLITE_DONE) {
            all_ok = false;
            break;
        }
    }
    sqlite3_finalize(stmt);

    if (EndInternal(depth, epoch, all_ok)) {
        NotifyChanged();
        return true;
    }
    return false;
}

std::vector<MediaPoolRecord> KioskDatabase::GetRemovableUsbMedia() {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    std::vector<MediaPoolRecord> list;
    if (!m_db) return list;

    const char* sql = "SELECT id, file_path, file_sha1, media_type, physical_style, "
                      "volume_label, label_title, label_subtitle, label_font_style, "
                      "has_redbook_audio, is_write_protected, is_removable_usb, created_at, media_group "
                      "FROM media_pool WHERE is_removable_usb = 1 ORDER BY label_title ASC;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK) return list;

    while (sqlite3_step(stmt) == SQLITE_ROW) {
        MediaPoolRecord m;
        m.id = ColumnTextSafe(stmt, 0);
        m.file_path = ColumnTextSafe(stmt, 1);
        m.file_sha1 = ColumnTextSafe(stmt, 2);
        m.media_type = ColumnTextSafe(stmt, 3);
        m.physical_style = ColumnTextSafe(stmt, 4);
        m.volume_label = ColumnTextSafe(stmt, 5);
        m.label_title = ColumnTextSafe(stmt, 6);
        m.label_subtitle = ColumnTextSafe(stmt, 7);
        m.label_font_style = ColumnTextSafe(stmt, 8);
        m.has_redbook_audio = sqlite3_column_int(stmt, 9) != 0;
        m.is_write_protected = sqlite3_column_int(stmt, 10) != 0;
        m.is_removable_usb = sqlite3_column_int(stmt, 11) != 0;
        m.created_at = ColumnTextSafe(stmt, 12);
        m.media_group = ColumnTextSafe(stmt, 13);
        list.push_back(m);
    }
    sqlite3_finalize(stmt);
    return list;
}

int KioskDatabase::DeleteRemovableUsbMediaByPrefix(const std::string& mount_prefix) {
    int deleted = 0;
    {
        std::lock_guard<std::recursive_mutex> lock(m_mutex);
        if (!m_db || mount_prefix.empty()) return 0;

        std::vector<std::string> ids_to_delete;
        const char* sel_sql = "SELECT id, file_path FROM media_pool WHERE is_removable_usb = 1;";
        sqlite3_stmt* sel = nullptr;
        if (sqlite3_prepare_v2(m_db, sel_sql, -1, &sel, nullptr) == SQLITE_OK) {
            while (sqlite3_step(sel) == SQLITE_ROW) {
                const std::string id = ColumnTextSafe(sel, 0);
                const std::string fp = ColumnTextSafe(sel, 1);
                if (KioskHost::PathIsWithin(fp, mount_prefix)) {
                    ids_to_delete.push_back(id);
                }
            }
            sqlite3_finalize(sel);
        }

        if (!ids_to_delete.empty()) {
            const uint64_t epoch = m_epoch;
            const int depth = BeginInternal();
            if (depth == 0) {
                return 0;
            }
            bool ok = true;
            int pending_deleted = 0;
            const char* del_sql = "DELETE FROM media_pool WHERE id = ?;";
            sqlite3_stmt* del = nullptr;
            if (sqlite3_prepare_v2(m_db, del_sql, -1, &del, nullptr) != SQLITE_OK) {
                ok = false;
            } else {
                for (size_t i = 0; i < ids_to_delete.size(); ++i) {
                    sqlite3_reset(del);
                    sqlite3_bind_text(del, 1, ids_to_delete[i].c_str(), -1, SQLITE_TRANSIENT);
                    if (sqlite3_step(del) == SQLITE_DONE) {
                        ++pending_deleted;
                    } else {
                        ok = false;
                        break;
                    }
                }
                sqlite3_finalize(del);
            }
            deleted = EndInternal(depth, epoch, ok) ? pending_deleted : 0;
        }
    }
    if (deleted > 0) {
        NotifyChanged();
    }
    return deleted;
}

int KioskDatabase::PurgeStaleRemovableUsbMedia() {
    // 1. Snapshot removable USB rows under mutex
    std::vector<std::pair<std::string, std::string> > candidates;
    {
        std::lock_guard<std::recursive_mutex> lock(m_mutex);
        if (!m_db) return 0;

        const char* sel_sql = "SELECT id, file_path FROM media_pool WHERE is_removable_usb = 1;";
        sqlite3_stmt* sel = nullptr;
        if (sqlite3_prepare_v2(m_db, sel_sql, -1, &sel, nullptr) == SQLITE_OK) {
            while (sqlite3_step(sel) == SQLITE_ROW) {
                candidates.push_back(std::make_pair(ColumnTextSafe(sel, 0), ColumnTextSafe(sel, 1)));
            }
            sqlite3_finalize(sel);
        }
    }

    if (candidates.empty()) return 0;

    // 2. Check UTF-8-safe confirmed-missing status outside DB mutex (preserves rows on EACCES)
    std::vector<std::pair<std::string, std::string> > stale_entries;
    for (size_t i = 0; i < candidates.size(); ++i) {
        if (KioskHost::IsFileConfirmedMissing(candidates[i].second)) {
            stale_entries.push_back(candidates[i]);
        }
    }

    if (stale_entries.empty()) return 0;

    // 3. Batch-delete stale rows in a single transaction, revalidating is_removable_usb and file_path
    int deleted = 0;
    {
        std::lock_guard<std::recursive_mutex> lock(m_mutex);
        if (!m_db) return 0;

        const uint64_t epoch = m_epoch;
        const int depth = BeginInternal();
        if (depth == 0) {
            return 0;
        }
        bool ok = true;
        int pending_deleted = 0;
        const char* del_sql = "DELETE FROM media_pool WHERE id = ? AND is_removable_usb = 1 AND file_path = ?;";
        sqlite3_stmt* del = nullptr;
        if (sqlite3_prepare_v2(m_db, del_sql, -1, &del, nullptr) != SQLITE_OK) {
            ok = false;
        } else {
            for (size_t i = 0; i < stale_entries.size(); ++i) {
                sqlite3_reset(del);
                sqlite3_bind_text(del, 1, stale_entries[i].first.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(del, 2, stale_entries[i].second.c_str(), -1, SQLITE_TRANSIENT);
                if (sqlite3_step(del) == SQLITE_DONE) {
                    pending_deleted += sqlite3_changes(m_db);
                } else {
                    ok = false;
                    break;
                }
            }
            sqlite3_finalize(del);
        }
        deleted = EndInternal(depth, epoch, ok) ? pending_deleted : 0;
    }
    if (deleted > 0) {
        NotifyChanged();
    }
    return deleted;
}

// ----------------------------------------------------------------------------
// 5. Session Caddy Bindings
// ----------------------------------------------------------------------------

std::vector<CaddyBindingRecord> KioskDatabase::GetCaddyBindingsForMachine(const std::string& machine_id) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    std::vector<CaddyBindingRecord> list;
    if (!m_db || machine_id.empty()) return list;

    const char* sql = "SELECT c.id, c.machine_id, c.catalog_item_id, c.media_id, c.target_drive, c.slot_order, "
                      "m.file_path, m.media_type, m.label_title FROM caddy_bindings c "
                      "JOIN media_pool m ON c.media_id = m.id WHERE c.machine_id = ? "
                      "ORDER BY c.target_drive ASC, c.slot_order ASC;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK) return list;

    sqlite3_bind_text(stmt, 1, machine_id.c_str(), -1, SQLITE_TRANSIENT);
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        CaddyBindingRecord b;
        b.id = sqlite3_column_int(stmt, 0);
        b.machine_id = ColumnTextSafe(stmt, 1);
        b.catalog_item_id = ColumnTextSafe(stmt, 2);
        b.media_id = ColumnTextSafe(stmt, 3);
        b.target_drive = ColumnTextSafe(stmt, 4);
        b.slot_order = sqlite3_column_int(stmt, 5);
        b.resolved_file_path = ColumnTextSafe(stmt, 6);
        b.resolved_media_type = ColumnTextSafe(stmt, 7);
        b.resolved_label = ColumnTextSafe(stmt, 8);
        list.push_back(b);
    }
    sqlite3_finalize(stmt);
    return list;
}

std::vector<CaddyBindingRecord> KioskDatabase::GetCaddyBindingsForItem(const std::string& item_id) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    std::vector<CaddyBindingRecord> list;
    if (!m_db || item_id.empty()) return list;

    const char* sql = "SELECT c.id, c.machine_id, c.catalog_item_id, c.media_id, c.target_drive, c.slot_order, "
                      "m.file_path, m.media_type, m.label_title FROM caddy_bindings c "
                      "JOIN media_pool m ON c.media_id = m.id WHERE c.catalog_item_id = ? "
                      "ORDER BY c.target_drive ASC, c.slot_order ASC;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK) return list;

    sqlite3_bind_text(stmt, 1, item_id.c_str(), -1, SQLITE_TRANSIENT);
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        CaddyBindingRecord b;
        b.id = sqlite3_column_int(stmt, 0);
        b.machine_id = ColumnTextSafe(stmt, 1);
        b.catalog_item_id = ColumnTextSafe(stmt, 2);
        b.media_id = ColumnTextSafe(stmt, 3);
        b.target_drive = ColumnTextSafe(stmt, 4);
        b.slot_order = sqlite3_column_int(stmt, 5);
        b.resolved_file_path = ColumnTextSafe(stmt, 6);
        b.resolved_media_type = ColumnTextSafe(stmt, 7);
        b.resolved_label = ColumnTextSafe(stmt, 8);
        list.push_back(b);
    }
    sqlite3_finalize(stmt);
    return list;
}

bool KioskDatabase::AddCaddyBinding(const CaddyBindingRecord& binding) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_db || TxLostInternal() || binding.media_id.empty()) return false;
    if (binding.machine_id.empty() && binding.catalog_item_id.empty()) return false;

    const char* sql = "INSERT INTO caddy_bindings (machine_id, catalog_item_id, media_id, target_drive, slot_order) "
                      "VALUES (?, ?, ?, ?, ?);";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    BindTextOrNull(stmt, 1, binding.machine_id);
    BindTextOrNull(stmt, 2, binding.catalog_item_id);
    sqlite3_bind_text(stmt, 3, binding.media_id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 4, binding.target_drive.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 5, binding.slot_order);

    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc == SQLITE_DONE) { NotifyChanged(); return true; }
    return false;
}

bool KioskDatabase::DeleteCaddyBinding(int id) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_db || TxLostInternal() || id <= 0) return false;

    const char* sql = "DELETE FROM caddy_bindings WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    sqlite3_bind_int(stmt, 1, id);
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc == SQLITE_DONE) { NotifyChanged(); return true; }
    return false;
}

bool KioskDatabase::ClearCaddyBindingsForMachine(const std::string& machine_id) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_db || TxLostInternal() || machine_id.empty()) return false;

    const char* sql = "DELETE FROM caddy_bindings WHERE machine_id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    sqlite3_bind_text(stmt, 1, machine_id.c_str(), -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc == SQLITE_DONE) { NotifyChanged(); return true; }
    return false;
}

bool KioskDatabase::ClearCaddyBindingsForItem(const std::string& item_id) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_db || TxLostInternal() || item_id.empty()) return false;

    const char* sql = "DELETE FROM caddy_bindings WHERE catalog_item_id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    sqlite3_bind_text(stmt, 1, item_id.c_str(), -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc == SQLITE_DONE) { NotifyChanged(); return true; }
    return false;
}

// ----------------------------------------------------------------------------
// 6. Pre-Staged Operating System Distributions
// ----------------------------------------------------------------------------

std::vector<OSDistributionRecord> KioskDatabase::GetAllOSDistributions() {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    std::vector<OSDistributionRecord> list;
    if (!m_db) return list;

    const char* sql = "SELECT id, display_name, os_family, min_archetype_tier, recommended_hdd_mb, "
                      "filesystem_type, install_strategy, boot_floppy_media_id, install_cd_media_id, "
                      "unattended_answer_file FROM os_distributions ORDER BY min_archetype_tier ASC, display_name ASC;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK) return list;

    while (sqlite3_step(stmt) == SQLITE_ROW) {
        OSDistributionRecord os;
        os.id = ColumnTextSafe(stmt, 0);
        os.display_name = ColumnTextSafe(stmt, 1);
        os.os_family = ColumnTextSafe(stmt, 2);
        os.min_archetype_tier = sqlite3_column_int(stmt, 3);
        os.recommended_hdd_mb = sqlite3_column_int(stmt, 4);
        os.filesystem_type = ColumnTextSafe(stmt, 5);
        os.install_strategy = ColumnTextSafe(stmt, 6);
        os.boot_floppy_media_id = ColumnTextSafe(stmt, 7);
        os.install_cd_media_id = ColumnTextSafe(stmt, 8);
        os.unattended_answer_file = ColumnTextSafe(stmt, 9);
        list.push_back(os);
    }
    sqlite3_finalize(stmt);
    return list;
}

bool KioskDatabase::GetOSDistribution(const std::string& id, OSDistributionRecord& out_os) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_db || id.empty()) return false;

    const char* sql = "SELECT id, display_name, os_family, min_archetype_tier, recommended_hdd_mb, "
                      "filesystem_type, install_strategy, boot_floppy_media_id, install_cd_media_id, "
                      "unattended_answer_file FROM os_distributions WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    sqlite3_bind_text(stmt, 1, id.c_str(), -1, SQLITE_TRANSIENT);
    bool found = false;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        out_os.id = ColumnTextSafe(stmt, 0);
        out_os.display_name = ColumnTextSafe(stmt, 1);
        out_os.os_family = ColumnTextSafe(stmt, 2);
        out_os.min_archetype_tier = sqlite3_column_int(stmt, 3);
        out_os.recommended_hdd_mb = sqlite3_column_int(stmt, 4);
        out_os.filesystem_type = ColumnTextSafe(stmt, 5);
        out_os.install_strategy = ColumnTextSafe(stmt, 6);
        out_os.boot_floppy_media_id = ColumnTextSafe(stmt, 7);
        out_os.install_cd_media_id = ColumnTextSafe(stmt, 8);
        out_os.unattended_answer_file = ColumnTextSafe(stmt, 9);
        found = true;
    }
    sqlite3_finalize(stmt);
    return found;
}

bool KioskDatabase::InsertOSDistribution(const OSDistributionRecord& os) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_db || TxLostInternal() || os.id.empty()) return false;

    const char* sql = "INSERT INTO os_distributions (id, display_name, os_family, min_archetype_tier, "
                      "recommended_hdd_mb, filesystem_type, install_strategy, boot_floppy_media_id, "
                      "install_cd_media_id, unattended_answer_file) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?);";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    sqlite3_bind_text(stmt, 1, os.id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, os.display_name.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, os.os_family.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 4, os.min_archetype_tier);
    sqlite3_bind_int(stmt, 5, os.recommended_hdd_mb);
    sqlite3_bind_text(stmt, 6, os.filesystem_type.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 7, os.install_strategy.empty() ? "FLOPPY_SEQUENCE" : os.install_strategy.c_str(), -1, SQLITE_TRANSIENT);
    BindTextOrNull(stmt, 8, os.boot_floppy_media_id);
    BindTextOrNull(stmt, 9, os.install_cd_media_id);
    BindTextOrNull(stmt, 10, os.unattended_answer_file);

    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc == SQLITE_DONE) { NotifyChanged(); return true; }
    return false;
}

// ----------------------------------------------------------------------------
// 7. Software Signatures (Fingerprints)
// ----------------------------------------------------------------------------

bool KioskDatabase::FindSoftwareSignature(const std::string& exec_filename, const std::string& header_crc32, SoftwareSignatureRecord& out_sig) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_db || exec_filename.empty() || header_crc32.empty()) return false;

    const char* sql = "SELECT exec_filename, file_size_bytes, header_crc32, detected_title, "
                      "item_type, recommended_archetype FROM software_signatures "
                      "WHERE exec_filename = ? AND header_crc32 = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    sqlite3_bind_text(stmt, 1, exec_filename.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, header_crc32.c_str(), -1, SQLITE_TRANSIENT);

    bool found = false;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        out_sig.exec_filename = ColumnTextSafe(stmt, 0);
        out_sig.file_size_bytes = sqlite3_column_int64(stmt, 1);
        out_sig.header_crc32 = ColumnTextSafe(stmt, 2);
        out_sig.detected_title = ColumnTextSafe(stmt, 3);
        out_sig.item_type = ColumnTextSafe(stmt, 4);
        out_sig.recommended_archetype = ColumnTextSafe(stmt, 5);
        found = true;
    }
    sqlite3_finalize(stmt);
    return found;
}

bool KioskDatabase::InsertSoftwareSignature(const SoftwareSignatureRecord& sig) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_db || TxLostInternal() || sig.exec_filename.empty() || sig.header_crc32.empty()) return false;

    const char* sql = "INSERT OR REPLACE INTO software_signatures (exec_filename, file_size_bytes, "
                      "header_crc32, detected_title, item_type, recommended_archetype) "
                      "VALUES (?, ?, ?, ?, ?, ?);";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    sqlite3_bind_text(stmt, 1, sig.exec_filename.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 2, sig.file_size_bytes);
    sqlite3_bind_text(stmt, 3, sig.header_crc32.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 4, sig.detected_title.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 5, sig.item_type.c_str(), -1, SQLITE_TRANSIENT);
    BindTextOrNull(stmt, 6, sig.recommended_archetype);

    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc == SQLITE_DONE) { NotifyChanged(); return true; }
    return false;
}

void KioskDbSetBackupRenameFaultForTest(std::function<bool(const std::string& from)> fails) {
    std::lock_guard<std::mutex> lock(g_backup_rename_fault_mutex);
    g_backup_rename_fault = std::move(fails);
}

#endif // defined(C_KIOSK)
