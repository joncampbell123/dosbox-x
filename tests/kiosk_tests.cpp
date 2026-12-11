#include "config.h"

#if defined(C_DEBUG) && defined(C_KIOSK)

#include "kiosk_types.h"
#include "kiosk_db.h"
#include "kiosk_host.h"
#include "ingest/usb_bridge.h"
#include "machine/archetypes.h"
#include "machine/config_synthesizer.h"
#include "machine/kioskext_bin.h"
#include "machine/boot_injector.h"
#include "ingest/signature_matcher.h"
#include "ingest/image_crawler.h"
#include "ingest/conf_translator.h"
#include "ingest/archive_importer.h"
#include "ingest/archive/import_util.h"
#include "ingest/archive/process_runner.h"
#include "ingest/media_inspector.h"
#include <zlib.h>
#include "ui/kiosk_ui.h"
#include "imgui_internal.h" // ImGui::FindWindowByName: is the toast window drawn this frame?
#include "ui/input_router.h"
#include "ui/view_watchdog.h"
#include "ui/view_carousel.h"
#include "ui/view_wizard.h"
#include "ui/view_disk_caddy.h"
#include "ui/runtime_overlay.h"
#include "kiosk_main.h"
#include "control.h"
#include "kiosk_core.h"
#include "kiosk_frontend.h"
#include "services/job_worker.h"
#include "services/library_service.h"
#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <stdexcept>
#include "../src/dos/drives.h"
#include "emu_bridge/kiosk_media_bridge.h"
#include "bios_disk.h"
#include "ide.h"
#include "pic.h"
#include "timer.h"
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <thread>
#if defined(_WIN32)
#include <direct.h>
#include <io.h>
#include <sys/stat.h>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <poll.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#include <dirent.h>
#endif
#include "dosbox.h"
#include "SDL.h"
#include "sqlite3.h"

extern void Kiosk_ResetPort8900State(void);
extern void bochs_port_8900_write(Bitu port, Bitu val, Bitu iolen);

#include <gtest/gtest.h>
#include <string>
#include <vector>

namespace {

// Test-side file access for UTF-8 paths. Scratch files live next to the session dispatch image
// in %TEMP%, which sits under the user profile and may hold non-ASCII letters; the narrow
// streams and CRT calls would read those paths in the ANSI code page. MSVC's streams take a
// wide path; elsewhere the bytes are opened as given.
#if defined(_MSC_VER)
std::wstring KioskTestNativePath(const std::string& path) { return KioskHost::ToWide(path); }
#else
std::string KioskTestNativePath(const std::string& path) { return path; }
#endif

class KioskTestIfstream : public std::ifstream {
public:
    explicit KioskTestIfstream(const std::string& path, std::ios::openmode mode = std::ios::in)
        : std::ifstream(KioskTestNativePath(path).c_str(), mode) {}
};

class KioskTestOfstream : public std::ofstream {
public:
    explicit KioskTestOfstream(const std::string& path, std::ios::openmode mode = std::ios::out)
        : std::ofstream(KioskTestNativePath(path).c_str(), mode) {}
};

class KioskTestFstream : public std::fstream {
public:
    KioskTestFstream(const std::string& path, std::ios::openmode mode)
        : std::fstream(KioskTestNativePath(path).c_str(), mode) {}
};

int KioskTestRemove(const std::string& path) { return KioskHost::RemoveFile(path) ? 0 : -1; }

// A path no other test process uses: the session runtime directory is shared on Windows
// (%TEMP%), and its file names carry no process id there
std::string KioskTestPerProcessPath(const char* stem) {
#if defined(_WIN32)
    const unsigned long pid = static_cast<unsigned long>(GetCurrentProcessId());
#else
    const unsigned long pid = static_cast<unsigned long>(getpid());
#endif
    return KioskHost::GetSessionDispatchImagePath() + "." + stem + "_" + std::to_string(pid);
}

// Removes every file whose path starts with prefix (names the code under test chose, such as
// timestamped archives)
void KioskTestRemoveWithPrefix(const std::string& prefix) {
    const size_t slash = prefix.find_last_of("/\\");
    const std::string dir = slash == std::string::npos ? std::string(".") : prefix.substr(0, slash);
    const std::string stem = slash == std::string::npos ? prefix : prefix.substr(slash + 1);
#if defined(_WIN32)
    (void)stem;
    std::vector<std::wstring> names;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(KioskHost::ToWide(prefix + "*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            names.push_back(fd.cFileName);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    for (const std::wstring& n : names) _wremove((KioskHost::ToWide(dir) + L"\\" + n).c_str());
#else
    std::vector<std::string> names;
    if (DIR* d = opendir(dir.c_str())) {
        while (struct dirent* e = readdir(d)) {
            if (std::string(e->d_name).compare(0, stem.size(), stem) == 0) names.push_back(e->d_name);
        }
        closedir(d);
    }
    for (const std::string& n : names) KioskTestRemove(dir + "/" + n);
#endif
}

// Removes what KioskTestRemoveWithPrefix would, when it goes out of scope: also after a fatal
// assertion ends the test early
struct KioskTestPrefixCleanup {
    std::string prefix;
    ~KioskTestPrefixCleanup() { KioskTestRemoveWithPrefix(prefix); }
};

#if defined(_WIN32)
int KioskTestMkdir(const std::string& path) { return _wmkdir(KioskHost::ToWide(path).c_str()); }
int KioskTestRmdir(const std::string& path) { return _wrmdir(KioskHost::ToWide(path).c_str()); }
int KioskTestChdir(const std::string& path) { return _wchdir(KioskHost::ToWide(path).c_str()); }
#endif

} // namespace

namespace {

class KioskDatabaseFixture : public ::testing::Test {
protected:
    void SetUp() override {
        // Open a fresh isolated in-memory database for each test
        KioskDatabase::GetInstance().Open(":memory:");
    }

    void TearDown() override {
        KioskDatabase::GetInstance().Close();
    }
};

} // anonymous namespace

// ----------------------------------------------------------------------------
// Database Tests
// ----------------------------------------------------------------------------

TEST_F(KioskDatabaseFixture, SchemaInitializationAndMemoryFallback) {
    ASSERT_TRUE(KioskDatabase::GetInstance().IsOpen());
    EXPECT_FALSE(KioskDatabase::GetInstance().GetSQLiteVersion().empty());

    // Verify default config seeded
    KioskConfigRecord config;
    ASSERT_TRUE(KioskDatabase::GetInstance().GetConfig(config));
    EXPECT_EQ(1, config.id);
    EXPECT_EQ(30, config.boot_timeout_sec);
    EXPECT_STREQ("DEFAULT_DOSBOX", config.default_boot_action.c_str());
    EXPECT_STREQ("F12+D", config.overlay_hotkey.c_str());
    EXPECT_STREQ("SKEUOMORPHIC", config.default_caddy_view.c_str());
    EXPECT_TRUE(config.auto_mount_usb_docs);
}

TEST_F(KioskDatabaseFixture, InaccessiblePathFallsBackToMemory) {
    // Attempt to open a path in a nonexistent directory
    bool opened = KioskDatabase::GetInstance().Open("/invalid_nonexistent_root_dir_9999/catalog.db");
    EXPECT_TRUE(opened);
    EXPECT_TRUE(KioskDatabase::GetInstance().IsOpen());

    // Verify fallback to :memory: created the tables and default config
    KioskConfigRecord config;
    ASSERT_TRUE(KioskDatabase::GetInstance().GetConfig(config));
    EXPECT_EQ(1, config.id);
}

// ----------------------------------------------------------------------------
// Schema versions, lock waits and the in-memory fallback (Phase 9 part 12)
// ----------------------------------------------------------------------------
struct KioskTestDbFile {
    std::string path;
    explicit KioskTestDbFile(const char* tag)
        : path(KioskHost::GetSessionDispatchImagePath() + ".p12_" + tag + ".db") {
        Remove();
    }
    ~KioskTestDbFile() {
        KioskDatabase::GetInstance().Close();
        Remove();
    }
    void Remove() const {
        // ".bak": every clean open of a file catalog refreshes its backup (part 23)
        const char* suffixes[] = {"", "-wal", "-shm", "-journal", ".bak", ".bak-wal", ".bak-shm", ".bak.setting-aside", ".bak.setting-aside.kiosk-tmp", ".recovering"};
        for (const char* s : suffixes) KioskTestRemove((path + s).c_str());
    }
};

// Sets the runtime kiosk-mode gate (Kiosk_IsModeActive) for one test and restores it afterwards.
// Kiosk behaviour in upstream files (FDC, ATAPI, GL) runs only while it is set.
struct KioskTestModeGuard {
    bool previous;
    explicit KioskTestModeGuard(bool active) : previous(Kiosk_IsModeActive()) { Kiosk_SetModeActive(active); }
    ~KioskTestModeGuard() { Kiosk_SetModeActive(previous); }
};

// Runs SQL on a connection of its own; false on any error
static bool KioskTestRawExec(const std::string& path, const char* sql) {
    sqlite3* db = nullptr;
    const bool ok = sqlite3_open(path.c_str(), &db) == SQLITE_OK &&
                    sqlite3_exec(db, sql, nullptr, nullptr, nullptr) == SQLITE_OK;
    sqlite3_close(db);
    return ok;
}

static int KioskTestRawUserVersion(const std::string& path) {
    sqlite3* db = nullptr;
    sqlite3_stmt* st = nullptr;
    int version = -1;
    if (sqlite3_open(path.c_str(), &db) == SQLITE_OK &&
        sqlite3_prepare_v2(db, "PRAGMA user_version;", -1, &st, nullptr) == SQLITE_OK &&
        sqlite3_step(st) == SQLITE_ROW) {
        version = sqlite3_column_int(st, 0);
    }
    sqlite3_finalize(st);
    sqlite3_close(db);
    return version;
}

TEST(KioskSchemaTest, FreshFileGetsCurrentVersion) {
    KioskTestDbFile f("fresh");
    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(f.path));
    EXPECT_EQ(db.GetActiveDatabasePath(), f.path);
    EXPECT_FALSE(db.IsFallbackInMemory());
    EXPECT_EQ(db.GetSchemaVersion(), KioskDatabase::kSchemaVersion);
    db.Close();
    EXPECT_EQ(KioskTestRawUserVersion(f.path), KioskDatabase::kSchemaVersion);
}

// A file from before schema versions: user_version 0 and a media_pool without media_group
TEST(KioskSchemaTest, LegacyFileIsMigrated) {
    KioskTestDbFile f("legacy");
    ASSERT_TRUE(KioskTestRawExec(f.path,
        "CREATE TABLE media_pool (id TEXT PRIMARY KEY, file_path TEXT NOT NULL UNIQUE, file_sha1 TEXT,"
        " media_type TEXT NOT NULL, physical_style TEXT NOT NULL DEFAULT 'BEIGE_35', volume_label TEXT,"
        " label_title TEXT NOT NULL, label_subtitle TEXT,"
        " label_font_style TEXT NOT NULL DEFAULT 'DOT_MATRIX',"
        " has_redbook_audio BOOLEAN NOT NULL DEFAULT 0, is_write_protected BOOLEAN NOT NULL DEFAULT 0,"
        " is_removable_usb BOOLEAN NOT NULL DEFAULT 0, created_at DATETIME NOT NULL DEFAULT CURRENT_TIMESTAMP);"
        "INSERT INTO media_pool (id, file_path, media_type, label_title)"
        " VALUES ('m1', '/media/disk1.img', 'FLOPPY_35_1440K', 'Disk 1');"));
    ASSERT_EQ(KioskTestRawUserVersion(f.path), 0);

    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(f.path));
    EXPECT_FALSE(db.IsFallbackInMemory());
    EXPECT_EQ(db.GetSchemaVersion(), KioskDatabase::kSchemaVersion);
    MediaPoolRecord m;
    ASSERT_TRUE(db.GetMedia("m1", m)); // The old row survives
    EXPECT_EQ(m.label_title, "Disk 1");
    ASSERT_TRUE(db.AssignMediaGroupBatch({"m1"}, "Set A")); // The added column works
    ASSERT_TRUE(db.GetMedia("m1", m));
    EXPECT_EQ(m.media_group, "Set A");
    KioskConfigRecord config;
    EXPECT_TRUE(db.GetConfig(config)); // The missing tables were created and seeded
    EXPECT_EQ(db.GetCatalogId().size(), 32u); // v2: the catalog got its identity
}

// v1 (Phase 9 part 12) -> v3 (part 15): kiosk_meta with a catalog id (v2) and the publication
// receipts (v3); the data is kept. A v2 file keeps its catalog id and gains the receipts.
TEST(KioskSchemaTest, V1FileGainsACatalogId) {
    KioskTestDbFile f("v1_to_v3");
    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(f.path));
    MachineRecord mach;
    mach.id = "mach-v1";
    mach.display_name = "v1 rig";
    mach.archetype_id = KioskArchetypes::DX_386;
    mach.archetype_tier = 3;
    mach.boot_mode = BootMode::INTEGRATED_DOS;
    ASSERT_TRUE(db.InsertMachine(mach));
    db.Close();
    // Make it look like a file a v1 build wrote
    ASSERT_TRUE(KioskTestRawExec(f.path, "DROP TABLE kiosk_meta; DROP TABLE kiosk_publications; PRAGMA user_version = 1;"));
    ASSERT_TRUE(db.Open(f.path));
    EXPECT_FALSE(db.IsFallbackInMemory());
    EXPECT_EQ(KioskTestRawUserVersion(f.path), KioskDatabase::kSchemaVersion);
    const std::string catalog_id = db.GetCatalogId();
    EXPECT_EQ(catalog_id.size(), 32u);
    MachineRecord loaded;
    EXPECT_TRUE(db.GetMachine("mach-v1", loaded));
    EXPECT_TRUE(db.RecordPublicationIntent("catalog_item:a|catalog:" + catalog_id));
    db.Close();

    // A file a v2 build wrote (as the part 15 review build did)
    ASSERT_TRUE(KioskTestRawExec(f.path, "DROP TABLE kiosk_publications; PRAGMA user_version = 2;"));
    ASSERT_TRUE(db.Open(f.path));
    EXPECT_FALSE(db.IsFallbackInMemory());
    EXPECT_EQ(KioskTestRawUserVersion(f.path), KioskDatabase::kSchemaVersion);
    EXPECT_EQ(db.GetCatalogId(), catalog_id);
    EXPECT_TRUE(db.RecordPublicationIntent("catalog_item:b|catalog:" + catalog_id));
}

// ----------------------------------------------------------------------------
// Catalog damage after a power cut: check at open, restore the last good backup (Phase 9 §9.3)
// ----------------------------------------------------------------------------
// Makes a file read-only, and writable again on scope exit so the cleanup can delete it
struct KioskTestReadOnlyFile {
    std::string path;
    explicit KioskTestReadOnlyFile(const std::string& p) : path(p) { Set(true); }
    ~KioskTestReadOnlyFile() { Set(false); }
    void Set(bool read_only) const {
#if defined(_WIN32)
        _wchmod(KioskHost::ToWide(path).c_str(), read_only ? _S_IREAD : (_S_IREAD | _S_IWRITE));
#else
        chmod(path.c_str(), read_only ? 0444 : 0644);
#endif
    }
};

static bool KioskTestRunningAsRoot() {
#if defined(_WIN32)
    return false;
#else
    return geteuid() == 0; // chmod 0444 does not stop root
#endif
}

static bool KioskTestFileExists(const std::string& path) {
    return KioskHost::FileExists(path);
}

static std::string KioskTestQuickCheck(const std::string& path) {
    sqlite3* db = nullptr;
    sqlite3_stmt* st = nullptr;
    std::string result = "unopenable";
    if (sqlite3_open_v2(path.c_str(), &db, SQLITE_OPEN_READONLY, nullptr) == SQLITE_OK &&
        sqlite3_prepare_v2(db, "PRAGMA quick_check;", -1, &st, nullptr) == SQLITE_OK) {
        const int rc = sqlite3_step(st);
        const unsigned char* v = (rc == SQLITE_ROW) ? sqlite3_column_text(st, 0) : nullptr;
        result = v ? reinterpret_cast<const char*>(v) : std::string("error ") + std::to_string(rc);
    }
    sqlite3_finalize(st);
    sqlite3_close(db);
    return result;
}

// Overwrites <count> bytes at <offset> with <value>
static bool KioskTestOverwrite(const std::string& path, long offset, size_t count, unsigned char value) {
    std::FILE* f = KioskHost::OpenFile(path, "r+b");
    if (!f) return false;
    std::vector<unsigned char> junk(count, value);
    bool ok = std::fseek(f, offset, SEEK_SET) == 0 && std::fwrite(junk.data(), 1, junk.size(), f) == junk.size();
    ok = (std::fclose(f) == 0) && ok;
    return ok;
}

// Overwrites the start of the second page (a b-tree page) with garbage, as a torn write would
static bool KioskTestDamagePage2(const std::string& path) {
    std::FILE* f = KioskHost::OpenFile(path, "rb");
    if (!f) return false;
    unsigned char hdr[18] = {0};
    const bool read = std::fread(hdr, 1, sizeof(hdr), f) == sizeof(hdr);
    std::fclose(f);
    unsigned page_size = (static_cast<unsigned>(hdr[16]) << 8) | hdr[17];
    if (page_size == 1) page_size = 65536;
    return read && page_size >= 512 && KioskTestOverwrite(path, static_cast<long>(page_size), 256, 0xA5);
}

static bool KioskTestCopyFile(const std::string& from, const std::string& to) {
    std::string data;
    return KioskHost::ReadFileToString(from, data, static_cast<size_t>(64) << 20) && KioskHost::WriteStringToFile(to, data);
}

static void KioskTestAddMachine(KioskDatabase& db, const char* id) {
    MachineRecord mach;
    mach.id = id;
    mach.display_name = id;
    mach.archetype_id = KioskArchetypes::DX_386;
    mach.archetype_tier = 3;
    mach.boot_mode = BootMode::INTEGRATED_DOS;
    ASSERT_TRUE(db.InsertMachine(mach));
}

// A catalog with mach-in-backup in its backup (taken when the existing file is opened again)
// and mach-after-backup committed after that
static void KioskTestCatalogWithBackup(const std::string& path) {
    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(path));
    KioskTestAddMachine(db, "mach-in-backup");
    db.Close();
    ASSERT_TRUE(db.Open(path));
    KioskTestAddMachine(db, "mach-after-backup");
    db.Close();
    ASSERT_EQ(KioskTestQuickCheck(KioskDatabase::BackupPathFor(path)), "ok");
}

// kiosk_meta 'catalog_id' read on a connection of its own; empty if it cannot be read
static std::string ReadCatalogIdForTest(const std::string& path) {
    sqlite3* db = nullptr;
    sqlite3_stmt* st = nullptr;
    std::string id;
    if (sqlite3_open_v2(path.c_str(), &db, SQLITE_OPEN_READONLY, nullptr) == SQLITE_OK &&
        sqlite3_prepare_v2(db, "SELECT value FROM kiosk_meta WHERE key = 'catalog_id';", -1, &st, nullptr) == SQLITE_OK &&
        sqlite3_step(st) == SQLITE_ROW && sqlite3_column_text(st, 0)) {
        id = reinterpret_cast<const char*>(sqlite3_column_text(st, 0));
    }
    sqlite3_finalize(st);
    sqlite3_close(db);
    return id;
}

// Overwrites the b-tree page header of an index's root page: quick_check fails, while other
// tables (kiosk_meta) stay readable
static bool KioskTestCorruptIndex(const std::string& path, const char* index) {
    sqlite3* db = nullptr;
    sqlite3_stmt* st = nullptr;
    long root = 0;
    int page_size = 0;
    if (sqlite3_open(path.c_str(), &db) == SQLITE_OK) {
        if (sqlite3_prepare_v2(db, "SELECT rootpage FROM sqlite_master WHERE name = ?1;", -1, &st, nullptr) == SQLITE_OK) {
            sqlite3_bind_text(st, 1, index, -1, SQLITE_STATIC);
            if (sqlite3_step(st) == SQLITE_ROW) root = static_cast<long>(sqlite3_column_int64(st, 0));
        }
        sqlite3_finalize(st);
        st = nullptr;
        sqlite3_exec(db, "PRAGMA wal_checkpoint(TRUNCATE); PRAGMA journal_mode = DELETE;", nullptr, nullptr, nullptr);
        if (sqlite3_prepare_v2(db, "PRAGMA page_size;", -1, &st, nullptr) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW) {
            page_size = sqlite3_column_int(st, 0);
        }
        sqlite3_finalize(st);
    }
    sqlite3_close(db);
    return root > 1 && page_size >= 512 && KioskTestOverwrite(path, (root - 1) * page_size, 8, 0xA5);
}

// Removes what a recovery left beside the test file
struct KioskTestRecoveryLeftovers {
    KioskDbRecoveryNote note;
    ~KioskTestRecoveryLeftovers() {
        const char* suffixes[] = {"", "-wal", "-shm", "-journal"};
        for (const std::string& p : {note.damaged_copy, note.damaged_backup, note.leftover_sidecars}) {
            if (p.empty()) continue;
            for (const char* s : suffixes) KioskTestRemove((p + s).c_str());
        }
    }
};

TEST(KioskCatalogRecoveryTest, BackupIsTakenOnlyFromACatalogThatWasAlreadyThere) {
    KioskTestDbFile f("bak_clean");
    KioskDatabase& db = KioskDatabase::GetInstance();
    const std::string bak = KioskDatabase::BackupPathFor(f.path);
    ASSERT_TRUE(db.Open(f.path)); // Creates the catalog: nothing worth backing up yet
    EXPECT_FALSE(KioskTestFileExists(bak));
    KioskTestAddMachine(db, "mach-bak-1");
    db.Close();
    ASSERT_TRUE(db.Open(f.path)); // The next start backs up what the previous session committed
    EXPECT_EQ(db.GetRecoveryNote().kind, KioskDbRecovery::NONE);
    db.Close();
    ASSERT_EQ(KioskTestQuickCheck(bak), "ok");
    std::string bytes;
    ASSERT_TRUE(KioskHost::ReadFileToString(bak, bytes, 1 << 20));
    ASSERT_GT(bytes.size(), 19u);
    EXPECT_EQ(bytes[18], 1) << "VACUUM INTO writes a rollback-journal file, readable without -wal/-shm";
    ASSERT_TRUE(db.Open(bak)); // Opening the backup itself shows its contents
    MachineRecord loaded;
    EXPECT_TRUE(db.GetMachine("mach-bak-1", loaded));
    db.Close();
    KioskTestRemove((bak + ".bak").c_str());
}

TEST(KioskCatalogRecoveryTest, DamagedCatalogIsRestoredFromTheLastBackup) {
    KioskTestDbFile f("bak_restore");
    KioskTestCatalogWithBackup(f.path);
    ASSERT_TRUE(KioskTestDamagePage2(f.path));
    ASSERT_NE(KioskTestQuickCheck(f.path), "ok");

    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(f.path));
    KioskTestRecoveryLeftovers left{db.GetRecoveryNote()};
    EXPECT_EQ(left.note.kind, KioskDbRecovery::RESTORED_BACKUP);
    EXPECT_FALSE(db.IsFallbackInMemory());
    EXPECT_EQ(db.GetActiveDatabasePath(), f.path);
    MachineRecord loaded;
    EXPECT_TRUE(db.GetMachine("mach-in-backup", loaded));
    EXPECT_FALSE(db.GetMachine("mach-after-backup", loaded)); // Committed after the backup: lost
    EXPECT_EQ(KioskTestQuickCheck(f.path), "ok");
    EXPECT_EQ(KioskTestQuickCheck(KioskDatabase::BackupPathFor(f.path)), "ok");
    ASSERT_FALSE(left.note.damaged_copy.empty());
    EXPECT_TRUE(KioskTestFileExists(left.note.damaged_copy)) << "the damaged file is kept for repair";
    EXPECT_NE(KioskTestQuickCheck(left.note.damaged_copy), "ok");
}

// A power cut after the damaged file was moved aside but before the backup copy landed, or
// e2fsck moving the catalog to lost+found: the next start finds no catalog beside a backup
TEST(KioskCatalogRecoveryTest, MissingCatalogIsRestoredFromItsBackupNotRecreatedEmpty) {
    KioskTestDbFile f("bak_missing");
    KioskTestCatalogWithBackup(f.path);
    const char* suffixes[] = {"", "-wal", "-shm"};
    for (const char* s : suffixes) KioskTestRemove((f.path + s).c_str());

    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(f.path));
    KioskTestRecoveryLeftovers left{db.GetRecoveryNote()};
    EXPECT_EQ(left.note.kind, KioskDbRecovery::RESTORED_BACKUP);
    EXPECT_TRUE(left.note.damaged_copy.empty());
    MachineRecord loaded;
    EXPECT_TRUE(db.GetMachine("mach-in-backup", loaded));
    db.Close();
    // The backup still holds the restored library (it was not replaced by an empty catalog)
    ASSERT_TRUE(db.Open(KioskDatabase::BackupPathFor(f.path)));
    EXPECT_TRUE(db.GetMachine("mach-in-backup", loaded));
    db.Close();
    KioskTestRemove((KioskDatabase::BackupPathFor(f.path) + ".bak").c_str());
}

// The restore itself is not acknowledged (its directory sync fails): the restored file is used,
// and a good backup remains, never one of an empty catalog. (The backup is refreshed from the
// restored copy, which is what the assertions on it check.)
TEST(KioskCatalogRecoveryTest, UnconfirmedRestoreStillLeavesAGoodBackup) {
    KioskTestDbFile f("bak_dirsync");
    KioskTestCatalogWithBackup(f.path);
    // The missing-catalog path syncs the directory only after placing the copy, so the injected
    // fault hits exactly that sync: the rename happened, its durability is unconfirmed
    const char* suffixes[] = {"", "-wal", "-shm"};
    for (const char* s : suffixes) KioskTestRemove((f.path + s).c_str());
    // The recovery marker's own sync (which a failure would stop) goes through first
    KioskSetDirectorySyncFaultInjection(true, /*syncs_to_let_through=*/1);
    KioskDatabase& db = KioskDatabase::GetInstance();
    const bool opened = db.Open(f.path);
    KioskSetDirectorySyncFaultInjection(false);
    ASSERT_TRUE(opened);
    KioskTestRecoveryLeftovers left{db.GetRecoveryNote()};
    EXPECT_EQ(left.note.kind, KioskDbRecovery::RESTORED_BACKUP);
    MachineRecord loaded;
    EXPECT_TRUE(db.GetMachine("mach-in-backup", loaded));
    db.Close();
    ASSERT_TRUE(db.Open(KioskDatabase::BackupPathFor(f.path)));
    EXPECT_TRUE(db.GetMachine("mach-in-backup", loaded)) << "the backup was replaced by an empty catalog";
    db.Close();
    KioskTestRemove((KioskDatabase::BackupPathFor(f.path) + ".bak").c_str());
}

// The real power-cut state: a hot WAL and -shm beside a damaged file. They move aside with it.
TEST(KioskCatalogRecoveryTest, AHotWalMovesAsideWithTheDamagedFile) {
    KioskTestDbFile f("bak_hotwal_src");
    KioskTestDbFile g("bak_hotwal");
    KioskTestCatalogWithBackup(f.path);
    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(f.path));
    KioskTestAddMachine(db, "mach-in-wal");
    // Copy the files while the connection still holds them: the WAL is not checkpointed
    ASSERT_TRUE(KioskTestFileExists(f.path + "-wal"));
    ASSERT_TRUE(KioskTestCopyFile(f.path, g.path));
    ASSERT_TRUE(KioskTestCopyFile(f.path + "-wal", g.path + "-wal"));
    ASSERT_TRUE(KioskTestCopyFile(f.path + "-shm", g.path + "-shm"));
    ASSERT_TRUE(KioskTestCopyFile(KioskDatabase::BackupPathFor(f.path), KioskDatabase::BackupPathFor(g.path)));
    db.Close();
    ASSERT_TRUE(KioskTestOverwrite(g.path, 0, 100, 0)); // A torn first page: "not a database"

    ASSERT_TRUE(db.Open(g.path));
    KioskTestRecoveryLeftovers left{db.GetRecoveryNote()};
    EXPECT_EQ(left.note.kind, KioskDbRecovery::RESTORED_BACKUP);
    EXPECT_TRUE(KioskTestFileExists(left.note.damaged_copy));
    // The failed check's close did not checkpoint the WAL into the damaged file and delete it
    EXPECT_TRUE(KioskTestFileExists(left.note.damaged_copy + "-wal")) << "the WAL went with its file";
    MachineRecord loaded;
    EXPECT_TRUE(db.GetMachine("mach-in-backup", loaded));
    EXPECT_FALSE(db.GetMachine("mach-in-wal", loaded)); // The old WAL was not replayed onto the backup
}

// A catalog that lost its WAL (cut off from it mid-recovery, or by e2fsck) is sound but older
// than its backup: the backup replaces it, and is never overwritten by it
TEST(KioskCatalogRecoveryTest, CatalogOlderThanItsBackupIsReplacedNotBackedUp) {
    KioskTestDbFile f("bak_older");
    KioskTestDbFile snapshot("bak_older_snap");
    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(f.path));
    KioskTestAddMachine(db, "mach-old");
    db.Close();
    ASSERT_TRUE(KioskTestCopyFile(f.path, snapshot.path)); // The state before the next backup
    ASSERT_TRUE(db.Open(f.path)); // Backs up mach-old with generation 1
    KioskTestAddMachine(db, "mach-new");
    db.Close();
    ASSERT_TRUE(db.Open(f.path)); // Generation 2, backup holds mach-new
    db.Close();
    const char* suffixes[] = {"-wal", "-shm"};
    for (const char* s : suffixes) KioskTestRemove((f.path + s).c_str());
    ASSERT_TRUE(KioskTestCopyFile(snapshot.path, f.path)); // Back to the old state, sound

    ASSERT_TRUE(db.Open(f.path));
    KioskTestRecoveryLeftovers left{db.GetRecoveryNote()};
    EXPECT_EQ(left.note.kind, KioskDbRecovery::RESTORED_BACKUP);
    MachineRecord loaded;
    EXPECT_TRUE(db.GetMachine("mach-new", loaded));
    db.Close();
    ASSERT_TRUE(db.Open(KioskDatabase::BackupPathFor(f.path)));
    EXPECT_TRUE(db.GetMachine("mach-new", loaded)) << "the older catalog overwrote the backup";
    db.Close();
    KioskTestRemove((KioskDatabase::BackupPathFor(f.path) + ".bak").c_str());
}

// An empty catalog file (truncated) opens as a new database: it is older than any backup
TEST(KioskCatalogRecoveryTest, EmptyCatalogFileIsReplacedByItsBackup) {
    KioskTestDbFile f("bak_empty");
    KioskTestCatalogWithBackup(f.path);
    const char* suffixes[] = {"-wal", "-shm"};
    for (const char* s : suffixes) KioskTestRemove((f.path + s).c_str());
    ASSERT_TRUE(KioskHost::WriteStringToFile(f.path, ""));
    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(f.path));
    KioskTestRecoveryLeftovers left{db.GetRecoveryNote()};
    EXPECT_EQ(left.note.kind, KioskDbRecovery::RESTORED_BACKUP);
    MachineRecord loaded;
    EXPECT_TRUE(db.GetMachine("mach-in-backup", loaded));
}

// e2fsck moved catalog.db away but its -wal and -shm stayed: they must not be replayed onto the
// restored backup
TEST(KioskCatalogRecoveryTest, MissingCatalogsLeftoverWalIsNotReplayedOntoTheBackup) {
    KioskTestDbFile f("bak_leftover_wal");
    KioskTestDbFile held("bak_leftover_wal_held");
    KioskTestCatalogWithBackup(f.path);
    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(f.path));
    KioskTestAddMachine(db, "mach-in-wal");
    ASSERT_TRUE(KioskTestCopyFile(f.path + "-wal", held.path + "-wal"));
    ASSERT_TRUE(KioskTestCopyFile(f.path + "-shm", held.path + "-shm"));
    db.Close();
    const char* suffixes[] = {"", "-wal", "-shm"};
    for (const char* s : suffixes) KioskTestRemove((f.path + s).c_str());
    ASSERT_TRUE(KioskTestCopyFile(held.path + "-wal", f.path + "-wal"));
    ASSERT_TRUE(KioskTestCopyFile(held.path + "-shm", f.path + "-shm"));

    ASSERT_TRUE(db.Open(f.path));
    KioskTestRecoveryLeftovers left{db.GetRecoveryNote()};
    EXPECT_EQ(left.note.kind, KioskDbRecovery::RESTORED_BACKUP);
    EXPECT_TRUE(left.note.damaged_copy.empty()) << "no main file was moved";
    ASSERT_FALSE(left.note.leftover_sidecars.empty());
    EXPECT_TRUE(KioskTestFileExists(left.note.leftover_sidecars + "-wal")) << "the leftover WAL is kept aside";
    MachineRecord loaded;
    EXPECT_TRUE(db.GetMachine("mach-in-backup", loaded));
    EXPECT_FALSE(db.GetMachine("mach-in-wal", loaded));
    EXPECT_EQ(KioskTestQuickCheck(f.path), "ok");
}

// A missing catalog with no backup but its -wal left behind: the WAL is kept for repair (SQLite
// would delete it) and the user is told the library was reset
TEST(KioskCatalogRecoveryTest, OrphanWalWithoutABackupIsKept) {
    KioskTestDbFile f("orphan_wal");
    KioskTestDbFile held("orphan_wal_held");
    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(f.path)); // Created: no backup
    KioskTestAddMachine(db, "mach-orphan");
    ASSERT_TRUE(KioskTestCopyFile(f.path + "-wal", held.path + "-wal"));
    db.Close();
    const char* suffixes[] = {"", "-wal", "-shm"};
    for (const char* s : suffixes) KioskTestRemove((f.path + s).c_str());
    ASSERT_TRUE(KioskTestCopyFile(held.path + "-wal", f.path + "-wal"));
    ASSERT_FALSE(KioskTestFileExists(KioskDatabase::BackupPathFor(f.path)));

    ASSERT_TRUE(db.Open(f.path));
    KioskTestRecoveryLeftovers left{db.GetRecoveryNote()};
    EXPECT_EQ(left.note.kind, KioskDbRecovery::RESET);
    EXPECT_TRUE(left.note.damaged_copy.empty());
    ASSERT_FALSE(left.note.leftover_sidecars.empty());
    EXPECT_TRUE(KioskTestFileExists(left.note.leftover_sidecars + "-wal"));
}

// A backup this build cannot read right now (another process holds it) is not overwritten
TEST(KioskCatalogRecoveryTest, BackupThatCannotBeReadIsNotOverwritten) {
    KioskTestDbFile f("bak_unreadable");
    KioskTestCatalogWithBackup(f.path);
    const std::string bak = KioskDatabase::BackupPathFor(f.path);
    std::string before;
    ASSERT_TRUE(KioskHost::ReadFileToString(bak, before, 1 << 22));
    sqlite3* holder = nullptr;
    ASSERT_EQ(sqlite3_open(bak.c_str(), &holder), SQLITE_OK);
    std::unique_ptr<sqlite3, int (*)(sqlite3*)> holder_guard(holder, sqlite3_close);
    ASSERT_EQ(sqlite3_exec(holder, "BEGIN EXCLUSIVE;", nullptr, nullptr, nullptr), SQLITE_OK);
    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(f.path)); // A sound catalog: opens; only the backup step waits and gives up
    EXPECT_FALSE(db.IsFallbackInMemory());
    db.Close();
    sqlite3_exec(holder, "ROLLBACK;", nullptr, nullptr, nullptr);
    holder_guard.reset();
    std::string after;
    ASSERT_TRUE(KioskHost::ReadFileToString(bak, after, 1 << 22));
    EXPECT_EQ(before, after) << "the unreadable backup was replaced";
}

// A different catalog put at the path: its old backup is someone else's library, set aside, not
// restored over the catalog that was asked for
TEST(KioskCatalogRecoveryTest, AnotherCatalogsBackupIsSetAsideNotRestored) {
    KioskTestDbFile f("bak_foreign_id");
    KioskTestDbFile other("bak_foreign_id_other");
    KioskTestCatalogWithBackup(other.path); // Its backup holds mach-in-backup, generation >= 1
    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(other.path)); // One more start: a higher generation
    db.Close();
    ASSERT_TRUE(db.Open(f.path)); // A new catalog with its own identity
    KioskTestAddMachine(db, "mach-mine");
    db.Close();
    ASSERT_TRUE(KioskTestCopyFile(KioskDatabase::BackupPathFor(other.path), KioskDatabase::BackupPathFor(f.path)));

    ASSERT_TRUE(db.Open(f.path));
    EXPECT_EQ(db.GetRecoveryNote().kind, KioskDbRecovery::NONE);
    MachineRecord loaded;
    EXPECT_TRUE(db.GetMachine("mach-mine", loaded)) << "the requested catalog was replaced";
    EXPECT_FALSE(db.GetMachine("mach-in-backup", loaded));
    KioskTestRecoveryLeftovers left{db.GetRecoveryNote()};
    ASSERT_FALSE(left.note.damaged_backup.empty());
    EXPECT_TRUE(KioskTestFileExists(left.note.damaged_backup)) << "the foreign backup is kept";
    db.Close();
    const std::string bak = KioskDatabase::BackupPathFor(f.path);
    ASSERT_TRUE(db.Open(bak)); // Now its own backup
    EXPECT_TRUE(db.GetMachine("mach-mine", loaded));
    db.Close();
    // What opening the backup as a catalog left: its sidecars and its own backup
    const char* suffixes[] = {"-wal", "-shm", ".bak", ".bak-wal", ".bak-shm"};
    for (const char* s : suffixes) KioskTestRemove((bak + s).c_str());
}

// A 0-byte catalog with no backup and nothing left of an older one: a plain new library, no notice
TEST(KioskCatalogRecoveryTest, EmptyFileWithNothingLeftStartsSilently) {
    KioskTestDbFile f("empty_silent");
    ASSERT_TRUE(KioskHost::WriteStringToFile(f.path, ""));
    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(f.path));
    EXPECT_FALSE(db.IsFallbackInMemory());
    EXPECT_EQ(db.GetRecoveryNote().kind, KioskDbRecovery::NONE);
    db.Close();
}

// A backup from a newer version (after a downgrade) is neither restored (this build cannot open
// it) nor overwritten; the working catalog keeps opening
TEST(KioskCatalogRecoveryTest, NewerVersionBackupIsKeptAndNotRestored) {
    KioskTestDbFile f("bak_newer_schema");
    KioskTestCatalogWithBackup(f.path);
    const std::string bak = KioskDatabase::BackupPathFor(f.path);
    ASSERT_TRUE(KioskTestRawExec(bak, "UPDATE kiosk_meta SET value = '100' WHERE key = 'generation'; PRAGMA user_version = 99;"));
    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(f.path));
    EXPECT_FALSE(db.IsFallbackInMemory());
    EXPECT_EQ(db.GetRecoveryNote().kind, KioskDbRecovery::NONE);
    MachineRecord loaded;
    EXPECT_TRUE(db.GetMachine("mach-after-backup", loaded));
    db.Close();
    EXPECT_EQ(KioskTestRawUserVersion(bak), 99) << "the newer backup was overwritten";
}

#if !defined(_WIN32)
// The backup and a restored copy are never more readable than the catalog
TEST(KioskCatalogRecoveryTest, CopiesAreNoMoreReadableThanTheCatalog) {
    KioskTestDbFile f("bak_private");
    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(f.path));
    db.Close();
    ASSERT_EQ(chmod(f.path.c_str(), 0600), 0);
    // A copy is readable by its group only if that group is the catalog's
    auto group_safe = [](const std::string& copy, const std::string& catalog) {
        struct stat c, m;
        if (stat(copy.c_str(), &c) != 0 || stat(catalog.c_str(), &m) != 0) return false;
        return (c.st_mode & 0070) == 0 || (c.st_gid == m.st_gid && (c.st_mode & 0070 & ~(m.st_mode & 0070)) == 0);
    };
    struct UmaskGuard {
        mode_t old;
        ~UmaskGuard() { umask(old); }
    } umask_guard{umask(022)};
    ASSERT_TRUE(db.Open(f.path)); // Takes the backup
    db.Close();
    const std::string bak = KioskDatabase::BackupPathFor(f.path);
    struct stat st;
    ASSERT_EQ(stat(bak.c_str(), &st), 0);
    EXPECT_EQ(st.st_mode & 0077, 0u) << "the backup is readable by others";
    ASSERT_EQ(chmod(bak.c_str(), 0400), 0); // A read-only backup still restores
    const char* suffixes[] = {"", "-wal", "-shm"};
    for (const char* s : suffixes) KioskTestRemove((f.path + s).c_str());
    ASSERT_TRUE(db.Open(f.path)); // Restores the backup
    EXPECT_FALSE(db.IsFallbackInMemory());
    KioskTestRecoveryLeftovers left{db.GetRecoveryNote()};
    EXPECT_EQ(left.note.kind, KioskDbRecovery::RESTORED_BACKUP);
    db.Close();
    ASSERT_EQ(stat(f.path.c_str(), &st), 0);
    EXPECT_EQ(st.st_mode & 0077, 0u) << "the restored catalog is readable by others";
    EXPECT_EQ(st.st_mode & 0600, 0600u) << "the restored catalog is not writable";

    // A group-readable catalog in a group other than the one new files get (a supplementary
    // group): its backup keeps that group, or is not group-readable at all
    gid_t groups[64];
    const int n = getgroups(64, groups);
    gid_t other_group = getegid();
    for (int i = 0; i < n; ++i) {
        if (groups[i] != getegid()) { other_group = groups[i]; break; }
    }
    if (other_group != getegid()) {
        ASSERT_EQ(chown(f.path.c_str(), static_cast<uid_t>(-1), other_group), 0);
    }
    ASSERT_EQ(chmod(f.path.c_str(), 0640), 0);
    KioskTestRemove(bak.c_str());
    ASSERT_TRUE(db.Open(f.path)); // Takes a new backup
    db.Close();
    EXPECT_TRUE(group_safe(bak, f.path)) << "the backup is readable by a group the catalog is not";
    ASSERT_EQ(stat(bak.c_str(), &st), 0);
    EXPECT_EQ(st.st_mode & 0007, 0u);
}
#endif

// A backup holding only kiosk_meta (no catalog tables) is not a library: never restored
TEST(KioskCatalogRecoveryTest, BackupWithoutTheCatalogTablesIsNotRestored) {
    KioskTestDbFile f("bak_meta_only");
    const std::string bak = KioskDatabase::BackupPathFor(f.path);
    ASSERT_TRUE(KioskTestRawExec(bak,
        "CREATE TABLE kiosk_meta (key TEXT PRIMARY KEY, value TEXT);"
        "INSERT INTO kiosk_meta VALUES ('catalog_id', 'someone'), ('generation', '5');"
        "PRAGMA user_version = 3;"));
    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(f.path)); // No catalog, only that backup
    KioskTestRecoveryLeftovers left{db.GetRecoveryNote()};
    EXPECT_EQ(left.note.kind, KioskDbRecovery::RESET) << "a kiosk_meta-only file was restored";
    EXPECT_FALSE(left.note.damaged_backup.empty()) << "set aside, kept";
    db.Close();
    EXPECT_TRUE(KioskTestRawExec(f.path, "SELECT 1 FROM catalog_items LIMIT 1;")) << "the new catalog has its tables";
}

// The restore holds what passed inspection, including rows only in the backup's WAL
TEST(KioskCatalogRecoveryTest, RestoreIncludesTheBackupsWal) {
    KioskTestDbFile f("bak_with_wal");
    KioskTestCatalogWithBackup(f.path);
    const std::string bak = KioskDatabase::BackupPathFor(f.path);
    sqlite3* raw = nullptr;
    ASSERT_EQ(sqlite3_open(bak.c_str(), &raw), SQLITE_OK);
    sqlite3_db_config(raw, SQLITE_DBCONFIG_NO_CKPT_ON_CLOSE, 1, static_cast<int*>(nullptr));
    ASSERT_EQ(sqlite3_exec(raw, "PRAGMA journal_mode = WAL; PRAGMA wal_autocheckpoint = 0;"
                                "INSERT INTO kiosk_meta (key, value) VALUES ('probe', 'in-wal');",
                           nullptr, nullptr, nullptr), SQLITE_OK);
    sqlite3_close(raw);
    ASSERT_TRUE(KioskTestFileExists(bak + "-wal"));
    const char* suffixes[] = {"", "-wal", "-shm"};
    for (const char* s : suffixes) KioskTestRemove((f.path + s).c_str());

    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(f.path));
    KioskTestRecoveryLeftovers left{db.GetRecoveryNote()};
    EXPECT_EQ(left.note.kind, KioskDbRecovery::RESTORED_BACKUP);
    db.Close();
    sqlite3_stmt* st = nullptr;
    std::string probe;
    ASSERT_EQ(sqlite3_open(f.path.c_str(), &raw), SQLITE_OK);
    if (sqlite3_prepare_v2(raw, "SELECT value FROM kiosk_meta WHERE key = 'probe';", -1, &st, nullptr) == SQLITE_OK &&
        sqlite3_step(st) == SQLITE_ROW) {
        probe = reinterpret_cast<const char*>(sqlite3_column_text(st, 0));
    }
    sqlite3_finalize(st);
    sqlite3_close(raw);
    EXPECT_EQ(probe, "in-wal") << "the restored copy lost the rows in the backup's WAL";
    // The refreshed backup does not inherit the old one's WAL (it would be replayed onto it)
    EXPECT_FALSE(KioskTestFileExists(bak + "-wal"));
    EXPECT_EQ(KioskTestQuickCheck(bak), "ok");
    ASSERT_TRUE(db.Open(f.path)); // And the next start finds it sound and its own
    EXPECT_EQ(db.GetRecoveryNote().kind, KioskDbRecovery::NONE);
    EXPECT_TRUE(db.GetRecoveryNote().damaged_backup.empty());
}

// A rollback journal left by the lost catalog (written in DELETE mode) is moved aside, not
// replayed as a hot journal onto the restored copy
TEST(KioskCatalogRecoveryTest, LeftoverRollbackJournalIsSetAside) {
    KioskTestDbFile f("bak_journal");
    KioskTestCatalogWithBackup(f.path);
    const char* suffixes[] = {"", "-wal", "-shm"};
    for (const char* s : suffixes) KioskTestRemove((f.path + s).c_str());
    ASSERT_TRUE(KioskHost::WriteStringToFile(f.path + "-journal", std::string(4096, 'J')));
    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(f.path));
    KioskTestRecoveryLeftovers left{db.GetRecoveryNote()};
    EXPECT_EQ(left.note.kind, KioskDbRecovery::RESTORED_BACKUP);
    EXPECT_FALSE(KioskTestFileExists(f.path + "-journal"));
    ASSERT_FALSE(left.note.leftover_sidecars.empty());
    EXPECT_TRUE(KioskTestFileExists(left.note.leftover_sidecars + "-journal")) << "kept aside";
    MachineRecord loaded;
    EXPECT_TRUE(db.GetMachine("mach-in-backup", loaded));
}

// A recovery cut short after it set the only backup aside: the next start has no catalog, no
// backup and no sidecars, but its marker still says a recovery was under way, so the reset is
// announced (and the marker goes once the catalog opens)
TEST(KioskCatalogRecoveryTest, InterruptedRecoveryIsStillAnnounced) {
    KioskTestDbFile f("recovering");
    ASSERT_TRUE(KioskHost::WriteStringToFile(f.path + ".recovering", "recovering\n"));
    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(f.path));
    EXPECT_EQ(db.GetRecoveryNote().kind, KioskDbRecovery::RESET);
    EXPECT_FALSE(KioskTestFileExists(f.path + ".recovering"));
    db.Close();
    ASSERT_TRUE(db.Open(f.path)); // And only once
    EXPECT_EQ(db.GetRecoveryNote().kind, KioskDbRecovery::NONE);
}

// Makes the recovery marker unwritable: a non-empty directory where its temporary file goes
struct KioskTestBlockedRecoveryMarker {
    std::string dir, inner;
    explicit KioskTestBlockedRecoveryMarker(const std::string& catalog)
        : dir(catalog + ".recovering.kiosk-tmp"), inner(dir + "/keep") {
#if defined(_WIN32)
        KioskTestMkdir(dir);
#else
        mkdir(dir.c_str(), 0700);
#endif
        KioskHost::WriteStringToFile(inner, "x");
    }
    ~KioskTestBlockedRecoveryMarker() {
        KioskTestRemove(inner);
#if defined(_WIN32)
        KioskTestRmdir(dir);
#else
        rmdir(dir.c_str());
#endif
    }
};

// Without the marker, a cut after the backup moves could not be announced: nothing moves
TEST(KioskCatalogRecoveryTest, RecoveryThatCannotBeRecordedMovesNothing) {
    KioskTestDbFile f("recovering_blocked");
    KioskTestCatalogWithBackup(f.path);
    ASSERT_TRUE(KioskTestDamagePage2(f.path));
    const std::string bak = KioskDatabase::BackupPathFor(f.path);
    KioskTestBlockedRecoveryMarker blocked(f.path);
    ASSERT_TRUE(KioskTestFileExists(blocked.inner));

    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(f.path)); // Damaged: falls back to memory
    EXPECT_TRUE(db.IsFallbackInMemory());
    EXPECT_EQ(db.GetRecoveryNote().kind, KioskDbRecovery::NONE);
    db.Close();
    EXPECT_TRUE(KioskTestFileExists(f.path));
    EXPECT_NE(KioskTestQuickCheck(f.path), "ok") << "the damaged catalog was replaced without a recovery marker";
    EXPECT_EQ(KioskTestQuickCheck(bak), "ok");

    KioskTestRemove(f.path); // Missing, beside its backup: no restore either
    for (const char* s : {"-wal", "-shm"}) KioskTestRemove(f.path + s);
    ASSERT_TRUE(db.Open(f.path));
    EXPECT_TRUE(db.IsFallbackInMemory());
    db.Close();
    EXPECT_FALSE(KioskTestFileExists(f.path)) << "restored without a recovery marker";
    EXPECT_EQ(KioskTestQuickCheck(bak), "ok");
}

// A marker whose directory sync fails is not durable: the recovery waits for the next start,
// which finds the marker and finishes it
TEST(KioskCatalogRecoveryTest, UnsyncedRecoveryMarkerWaitsForTheNextStart) {
    KioskTestDbFile f("recovering_unsynced");
    KioskTestCatalogWithBackup(f.path);
    for (const char* s : {"", "-wal", "-shm"}) KioskTestRemove(f.path + s);
    KioskSetDirectorySyncFaultInjection(true); // Taken by the marker's write
    KioskDatabase& db = KioskDatabase::GetInstance();
    const bool opened = db.Open(f.path);
    KioskSetDirectorySyncFaultInjection(false);
    ASSERT_TRUE(opened);
    EXPECT_TRUE(db.IsFallbackInMemory());
    db.Close();
    EXPECT_FALSE(KioskTestFileExists(f.path)) << "restored without a durable marker";
    EXPECT_TRUE(KioskTestFileExists(f.path + ".recovering"));

    ASSERT_TRUE(db.Open(f.path));
    KioskTestRecoveryLeftovers left{db.GetRecoveryNote()};
    EXPECT_EQ(left.note.kind, KioskDbRecovery::RESTORED_BACKUP);
    MachineRecord loaded;
    EXPECT_TRUE(db.GetMachine("mach-in-backup", loaded));
    EXPECT_FALSE(KioskTestFileExists(f.path + ".recovering"));
}

// A marker an earlier start left may never have reached the disk: it is synced before it is
// trusted, and nothing moves until it is
TEST(KioskCatalogRecoveryTest, ExistingRecoveryMarkerIsSyncedBeforeItIsTrusted) {
    KioskTestDbFile f("recovering_existing");
    KioskTestCatalogWithBackup(f.path);
    for (const char* s : {"", "-wal", "-shm"}) KioskTestRemove(f.path + s);
    ASSERT_TRUE(KioskHost::WriteStringToFile(f.path + ".recovering", "recovering\n"));
    KioskSetDirectorySyncFaultInjection(true); // Taken by the existing marker's sync
    KioskDatabase& db = KioskDatabase::GetInstance();
    const bool opened = db.Open(f.path);
    KioskSetDirectorySyncFaultInjection(false);
    ASSERT_TRUE(opened);
    EXPECT_TRUE(db.IsFallbackInMemory());
    db.Close();
    EXPECT_FALSE(KioskTestFileExists(f.path)) << "restored on an unsynced marker";

    ASSERT_TRUE(db.Open(f.path));
    KioskTestRecoveryLeftovers left{db.GetRecoveryNote()};
    EXPECT_EQ(left.note.kind, KioskDbRecovery::RESTORED_BACKUP);
}

// A malformed generation is unreadable, not 0: the catalog is not taken as older than its backup
TEST(KioskCatalogRecoveryTest, MalformedGenerationDoesNotReplaceTheCatalog) {
    // 'bad', and '0' followed by a NUL and 'bad' (a C string would read it as 0)
    for (const char* value : {"'bad'", "CAST(X'3000626164' AS TEXT)"}) {
        SCOPED_TRACE(value);
        KioskTestDbFile f("bad_generation");
        KioskTestCatalogWithBackup(f.path); // Catalog and backup at the same generation (>= 1)
        const std::string sql = std::string("UPDATE kiosk_meta SET value = ") + value + " WHERE key = 'generation';";
        ASSERT_TRUE(KioskTestRawExec(f.path, sql.c_str()));

        KioskDatabase& db = KioskDatabase::GetInstance();
        ASSERT_TRUE(db.Open(f.path));
        KioskTestRecoveryLeftovers left{db.GetRecoveryNote()};
        EXPECT_EQ(left.note.kind, KioskDbRecovery::NONE) << "replaced by its backup";
        MachineRecord loaded;
        EXPECT_TRUE(db.GetMachine("mach-after-backup", loaded));
        db.Close();
        ASSERT_TRUE(db.Open(KioskDatabase::BackupPathFor(f.path)));
        EXPECT_FALSE(db.GetMachine("mach-after-backup", loaded)) << "the backup was refreshed from it";
        db.Close();
        KioskTestRemove(KioskDatabase::BackupPathFor(f.path) + ".bak");
    }
}

// A malformed backup generation means a damaged backup (every backup is written with a valid
// one): never restored over the catalog, and never overwritten either. It is set aside with its
// rows, and a fresh backup takes its place, so backups do not stop.
TEST(KioskCatalogRecoveryTest, BackupWithAMalformedGenerationIsKept) {
    for (const char* value : {"'2bad'", "CAST(X'3200626164' AS TEXT)"}) {
        SCOPED_TRACE(value);
        KioskTestDbFile f("bad_bak_generation");
        KioskTestCatalogWithBackup(f.path);
        const std::string bak = KioskDatabase::BackupPathFor(f.path);
        const std::string sql = std::string("UPDATE kiosk_meta SET value = ") + value +
                                " WHERE key = 'generation'; INSERT INTO kiosk_meta (key, value) VALUES ('probe', 'only-in-backup');";
        ASSERT_TRUE(KioskTestRawExec(bak, sql.c_str()));

        KioskDatabase& db = KioskDatabase::GetInstance();
        ASSERT_TRUE(db.Open(f.path));
        KioskTestRecoveryLeftovers left{db.GetRecoveryNote()};
        EXPECT_EQ(left.note.kind, KioskDbRecovery::NONE) << "replaced by a backup of unknown age";
        MachineRecord loaded;
        EXPECT_TRUE(db.GetMachine("mach-after-backup", loaded));
        db.Close();
        EXPECT_EQ(KioskTestQuickCheck(bak), "ok") << "backups stopped";
        ASSERT_FALSE(left.note.damaged_backup.empty()) << "not set aside";
        sqlite3* raw = nullptr;
        sqlite3_stmt* st = nullptr;
        int probes = 0;
        ASSERT_EQ(sqlite3_open_v2(left.note.damaged_backup.c_str(), &raw, SQLITE_OPEN_READONLY, nullptr), SQLITE_OK);
        if (sqlite3_prepare_v2(raw, "SELECT count(*) FROM kiosk_meta WHERE key = 'probe';", -1, &st, nullptr) == SQLITE_OK &&
        sqlite3_step(st) == SQLITE_ROW) {
        probes = sqlite3_column_int(st, 0);
        }
        sqlite3_finalize(st);
        sqlite3_close(raw);
        EXPECT_EQ(probes, 1) << "the set-aside backup lost its rows";
    }
}

// A refresh never writes a generation the next open could not read back
TEST(KioskCatalogRecoveryTest, GenerationStopsAtItsLargestReadableValue) {
    KioskTestDbFile f("max_generation");
    KioskTestCatalogWithBackup(f.path);
    const char* sql = "UPDATE kiosk_meta SET value = '999999999999999999' WHERE key = 'generation';";
    ASSERT_TRUE(KioskTestRawExec(f.path, sql));
    ASSERT_TRUE(KioskTestRawExec(KioskDatabase::BackupPathFor(f.path), sql));
    KioskDatabase& db = KioskDatabase::GetInstance();
    for (int start = 0; start < 2; ++start) {
        ASSERT_TRUE(db.Open(f.path));
        EXPECT_EQ(db.GetRecoveryNote().kind, KioskDbRecovery::NONE);
        db.Close();
    }
    sqlite3* raw = nullptr;
    sqlite3_stmt* st = nullptr;
    std::string value;
    ASSERT_EQ(sqlite3_open_v2(f.path.c_str(), &raw, SQLITE_OPEN_READONLY, nullptr), SQLITE_OK);
    if (sqlite3_prepare_v2(raw, "SELECT value FROM kiosk_meta WHERE key = 'generation';", -1, &st, nullptr) == SQLITE_OK &&
        sqlite3_step(st) == SQLITE_ROW) {
        value = reinterpret_cast<const char*>(sqlite3_column_text(st, 0));
    }
    sqlite3_finalize(st);
    sqlite3_close(raw);
    EXPECT_EQ(value, "999999999999999999") << "a refresh wrote a generation past the readable range";
}

// A record left over from a set-aside that did finish (its archive's main file is there, so
// only forgetting the record failed) is dropped: it never moves a good backup onto that archive
TEST(KioskCatalogRecoveryTest, StaleSetAsideRecordIsDropped) {
    KioskTestDbFile f("bak_stale_record");
    KioskTestCatalogWithBackup(f.path);
    const std::string bak = KioskDatabase::BackupPathFor(f.path);
    const std::string archive = bak + ".damaged-stale";
    KioskTestPrefixCleanup archives{bak + ".damaged-"};
    ASSERT_TRUE(KioskHost::WriteStringToFile(archive, "an earlier archive"));
    ASSERT_TRUE(KioskHost::WriteStringToFile(bak + ".setting-aside", archive + "\n"));

    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(f.path));
    EXPECT_EQ(db.GetRecoveryNote().kind, KioskDbRecovery::NONE);
    EXPECT_TRUE(db.GetRecoveryNote().damaged_backup.empty()) << "the good backup was set aside";
    db.Close();
    EXPECT_FALSE(KioskTestFileExists(bak + ".setting-aside"));
    std::string kept;
    ASSERT_TRUE(KioskHost::ReadFileToString(archive, kept, 4096));
    EXPECT_EQ(kept, "an earlier archive") << "the earlier archive was replaced";
    EXPECT_EQ(KioskTestQuickCheck(bak), "ok");
}

// A set-aside that can neither finish nor undo its moves keeps the backup and its WAL under one
// archive name: the backup is not read as one meanwhile, and the next start finishes the move
TEST(KioskCatalogRecoveryTest, InterruptedSetAsideFinishesUnderTheSameName) {
    KioskTestDbFile f("bak_split_retry");
    KioskTestDbFile other("bak_split_retry_other");
    KioskTestCatalogWithBackup(other.path);
    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(f.path)); // Its own identity: the copied backup is foreign
    db.Close();
    const std::string bak = KioskDatabase::BackupPathFor(f.path);
    KioskTestPrefixCleanup archives{bak + ".damaged-"}; // Archives this test makes, even if it stops early
    ASSERT_TRUE(KioskTestCopyFile(KioskDatabase::BackupPathFor(other.path), bak));
    sqlite3* raw = nullptr;
    ASSERT_EQ(sqlite3_open(bak.c_str(), &raw), SQLITE_OK);
    sqlite3_db_config(raw, SQLITE_DBCONFIG_NO_CKPT_ON_CLOSE, 1, static_cast<int*>(nullptr));
    ASSERT_EQ(sqlite3_exec(raw, "PRAGMA journal_mode = WAL; PRAGMA wal_autocheckpoint = 0;"
                                "INSERT INTO kiosk_meta (key, value) VALUES ('probe', 'in-wal');",
                           nullptr, nullptr, nullptr), SQLITE_OK);
    sqlite3_close(raw);
    ASSERT_TRUE(KioskTestFileExists(bak + "-wal"));
    struct FaultGuard {
        ~FaultGuard() { KioskDbSetBackupRenameFaultForTest(nullptr); }
    } guard;
    // The main file cannot move, and neither can the WAL come back
    KioskDbSetBackupRenameFaultForTest([bak](const std::string& from) {
        return from == bak || (from != bak + "-wal" && from.size() > 4 && from.compare(from.size() - 4, 4, "-wal") == 0);
    });

    ASSERT_TRUE(db.Open(f.path));
    EXPECT_TRUE(db.GetRecoveryNote().damaged_backup.empty());
    db.Close();
    std::string aside;
    ASSERT_TRUE(KioskHost::ReadFileToString(bak + ".setting-aside", aside, 4096)) << "the archive name was not kept";
    while (!aside.empty() && (aside.back() == '\n' || aside.back() == '\r')) aside.pop_back();
    EXPECT_TRUE(KioskTestFileExists(bak));
    EXPECT_TRUE(KioskTestFileExists(aside + "-wal"));
    EXPECT_FALSE(KioskTestFileExists(bak + "-wal"));

    // A second attempt whose main move fails again (its own moves undone) keeps the record: the
    // WAL is still under the archive name
    KioskDbSetBackupRenameFaultForTest([bak](const std::string& from) { return from == bak; });
    ASSERT_TRUE(db.Open(f.path));
    EXPECT_TRUE(db.GetRecoveryNote().damaged_backup.empty());
    db.Close();
    EXPECT_TRUE(KioskTestFileExists(bak + ".setting-aside")) << "the record was dropped with the WAL still aside";
    EXPECT_TRUE(KioskTestFileExists(aside + "-wal"));

    KioskDbSetBackupRenameFaultForTest(nullptr);
    ASSERT_TRUE(db.Open(f.path)); // Finishes the move, to the same name
    KioskTestRecoveryLeftovers left{db.GetRecoveryNote()};
    db.Close();
    EXPECT_EQ(left.note.damaged_backup, aside);
    EXPECT_TRUE(KioskTestFileExists(aside));
    EXPECT_TRUE(KioskTestFileExists(aside + "-wal"));
    EXPECT_FALSE(KioskTestFileExists(bak + ".setting-aside"));
    std::string probe;
    sqlite3_stmt* st = nullptr;
    ASSERT_EQ(sqlite3_open_v2(aside.c_str(), &raw, SQLITE_OPEN_READONLY, nullptr), SQLITE_OK);
    if (sqlite3_prepare_v2(raw, "SELECT value FROM kiosk_meta WHERE key = 'probe';", -1, &st, nullptr) == SQLITE_OK &&
        sqlite3_step(st) == SQLITE_ROW) {
        probe = reinterpret_cast<const char*>(sqlite3_column_text(st, 0));
    }
    sqlite3_finalize(st);
    sqlite3_close(raw);
    EXPECT_EQ(probe, "in-wal") << "the archived backup lost its WAL";
}

// A backup refresh that cannot fold the old backup's WAL into it (another reader holds it)
// leaves the old backup complete, WAL included
TEST(KioskCatalogRecoveryTest, RefreshKeepsTheOldBackupsWalWhenItCannotFoldIt) {
    KioskTestDbFile f("bak_wal_held");
    KioskTestCatalogWithBackup(f.path);
    const std::string bak = KioskDatabase::BackupPathFor(f.path);
    sqlite3* raw = nullptr;
    ASSERT_EQ(sqlite3_open(bak.c_str(), &raw), SQLITE_OK);
    sqlite3_db_config(raw, SQLITE_DBCONFIG_NO_CKPT_ON_CLOSE, 1, static_cast<int*>(nullptr));
    ASSERT_EQ(sqlite3_exec(raw, "PRAGMA journal_mode = WAL; PRAGMA wal_autocheckpoint = 0;"
                                "INSERT INTO kiosk_meta (key, value) VALUES ('probe', 'in-wal');",
                           nullptr, nullptr, nullptr), SQLITE_OK);
    // Still open, reading: the backup cannot leave WAL mode while this transaction lasts
    ASSERT_EQ(sqlite3_exec(raw, "BEGIN; SELECT count(*) FROM kiosk_meta;", nullptr, nullptr, nullptr), SQLITE_OK);
    std::unique_ptr<sqlite3, int (*)(sqlite3*)> holder(raw, sqlite3_close);

    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(f.path)); // Sound: only the refresh is at stake
    EXPECT_FALSE(db.IsFallbackInMemory());
    db.Close();
    sqlite3_exec(raw, "COMMIT;", nullptr, nullptr, nullptr);
    holder.reset();
    EXPECT_TRUE(KioskTestFileExists(bak + "-wal")) << "the old backup lost its WAL";
    EXPECT_TRUE(KioskTestFileExists(bak + "-shm")) << "a -shm another connection had mapped was removed";
    sqlite3_stmt* st = nullptr;
    std::string probe;
    ASSERT_EQ(sqlite3_open_v2(bak.c_str(), &raw, SQLITE_OPEN_READONLY, nullptr), SQLITE_OK);
    if (sqlite3_prepare_v2(raw, "SELECT value FROM kiosk_meta WHERE key = 'probe';", -1, &st, nullptr) == SQLITE_OK &&
        sqlite3_step(st) == SQLITE_ROW) {
        probe = reinterpret_cast<const char*>(sqlite3_column_text(st, 0));
    }
    sqlite3_finalize(st);
    sqlite3_close(raw);
    EXPECT_EQ(probe, "in-wal");
}

// A refresh folds the old backup's WAL into it first; leftovers of a backup that is gone are
// set aside, and do not stop the catalog from being backed up again
TEST(KioskCatalogRecoveryTest, RefreshFoldsOrSetsAsideTheOldBackupsSidecars) {
    KioskTestDbFile f("bak_fold");
    KioskTestCatalogWithBackup(f.path);
    const std::string bak = KioskDatabase::BackupPathFor(f.path);
    KioskTestPrefixCleanup archives{bak + ".damaged-"}; // The orphan below, kept aside under a timestamped name
    sqlite3* raw = nullptr;
    ASSERT_EQ(sqlite3_open(bak.c_str(), &raw), SQLITE_OK);
    sqlite3_db_config(raw, SQLITE_DBCONFIG_NO_CKPT_ON_CLOSE, 1, static_cast<int*>(nullptr));
    ASSERT_EQ(sqlite3_exec(raw, "PRAGMA journal_mode = WAL; PRAGMA wal_autocheckpoint = 0;"
                                "INSERT INTO kiosk_meta (key, value) VALUES ('probe', 'in-wal');",
                           nullptr, nullptr, nullptr), SQLITE_OK);
    sqlite3_close(raw);
    ASSERT_TRUE(KioskTestFileExists(bak + "-wal"));
    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(f.path));
    db.Close();
    EXPECT_FALSE(KioskTestFileExists(bak + "-wal"));
    EXPECT_EQ(KioskTestQuickCheck(bak), "ok");

    // The backup lost (lost+found), its WAL left behind
    ASSERT_TRUE(KioskHost::WriteStringToFile(bak + "-wal", "orphan"));
    KioskTestRemove(bak);
    ASSERT_TRUE(db.Open(f.path)); // A missing backup beside a sound catalog: no recovery, a refresh
    db.Close();
    EXPECT_EQ(KioskTestQuickCheck(bak), "ok") << "no new backup was written";
    EXPECT_FALSE(KioskTestFileExists(bak + "-wal")) << "the orphan WAL was left beside the new backup";
}

#if defined(_WIN32)
// A backup whose main file cannot follow its WAL aside (Windows: a handle without delete
// sharing holds it) keeps its WAL: the sidecars already moved are put back
TEST(KioskCatalogRecoveryTest, BackupThatCannotMoveKeepsItsWal) {
    KioskTestDbFile f("bak_split");
    KioskTestDbFile other("bak_split_other");
    KioskTestCatalogWithBackup(other.path);
    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(f.path)); // Its own identity: the copied backup is foreign
    db.Close();
    const std::string bak = KioskDatabase::BackupPathFor(f.path);
    ASSERT_TRUE(KioskTestCopyFile(KioskDatabase::BackupPathFor(other.path), bak));
    sqlite3* raw = nullptr;
    ASSERT_EQ(sqlite3_open(bak.c_str(), &raw), SQLITE_OK);
    sqlite3_db_config(raw, SQLITE_DBCONFIG_NO_CKPT_ON_CLOSE, 1, static_cast<int*>(nullptr));
    ASSERT_EQ(sqlite3_exec(raw, "PRAGMA journal_mode = WAL; PRAGMA wal_autocheckpoint = 0;"
                                "INSERT INTO kiosk_meta (key, value) VALUES ('probe', 'in-wal');",
                           nullptr, nullptr, nullptr), SQLITE_OK);
    sqlite3_close(raw);
    ASSERT_TRUE(KioskTestFileExists(bak + "-wal"));
    std::FILE* pin = _wfopen(KioskHost::ToWide(bak).c_str(), L"rb"); // No FILE_SHARE_DELETE
    ASSERT_TRUE(pin != nullptr);

    ASSERT_TRUE(db.Open(f.path));
    KioskTestRecoveryLeftovers left{db.GetRecoveryNote()};
    db.Close();
    std::fclose(pin);
    EXPECT_TRUE(left.note.damaged_backup.empty());
    EXPECT_TRUE(KioskTestFileExists(bak));
    EXPECT_TRUE(KioskTestFileExists(bak + "-wal")) << "the backup's WAL was left under the archive name";
    KioskTestRemove(other.path + ".bak");
}
#endif

// The same for a catalog older than its backup: it opens as it is and its backup is kept
TEST(KioskCatalogRecoveryTest, OlderCatalogKeepsItsBackupWhenRecoveryCannotBeRecorded) {
    KioskTestDbFile f("recovering_blocked_older");
    KioskTestDbFile snapshot("recovering_blocked_older_snap");
    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(f.path));
    KioskTestAddMachine(db, "mach-old");
    db.Close();
    ASSERT_TRUE(KioskTestCopyFile(f.path, snapshot.path));
    ASSERT_TRUE(db.Open(f.path));
    KioskTestAddMachine(db, "mach-new");
    db.Close();
    ASSERT_TRUE(db.Open(f.path)); // The backup holds mach-new
    db.Close();
    for (const char* s : {"-wal", "-shm"}) KioskTestRemove(f.path + s);
    ASSERT_TRUE(KioskTestCopyFile(snapshot.path, f.path));
    KioskTestBlockedRecoveryMarker blocked(f.path);

    ASSERT_TRUE(db.Open(f.path));
    EXPECT_EQ(db.GetRecoveryNote().kind, KioskDbRecovery::NONE);
    db.Close();
    ASSERT_TRUE(db.Open(KioskDatabase::BackupPathFor(f.path)));
    MachineRecord loaded;
    EXPECT_TRUE(db.GetMachine("mach-new", loaded)) << "the older catalog overwrote the backup";
    db.Close();
    KioskTestRemove(KioskDatabase::BackupPathFor(f.path) + ".bak");
}

// A v3 backup must have every v3 table: one without kiosk_publications is not restored (the
// migration of a current file would not recreate it)
TEST(KioskCatalogRecoveryTest, BackupMissingATableOfItsVersionIsNotRestored) {
    KioskTestDbFile f("bak_no_publications");
    KioskTestCatalogWithBackup(f.path);
    const std::string bak = KioskDatabase::BackupPathFor(f.path);
    ASSERT_TRUE(KioskTestRawExec(bak, "DROP TABLE kiosk_publications;"));
    KioskTestRemove(f.path);
    for (const char* s : {"-wal", "-shm"}) KioskTestRemove(f.path + s);

    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(f.path));
    KioskTestRecoveryLeftovers left{db.GetRecoveryNote()};
    EXPECT_EQ(left.note.kind, KioskDbRecovery::RESET) << "a backup without kiosk_publications was restored";
    EXPECT_FALSE(left.note.damaged_backup.empty()) << "set aside, kept";
}

// A damaged catalog whose identity can still be read does not take another catalog's backup
TEST(KioskCatalogRecoveryTest, DamagedCatalogDoesNotTakeAnotherCatalogsBackup) {
    KioskTestDbFile f("bak_foreign_damaged");
    KioskTestDbFile other("bak_foreign_damaged_other");
    KioskTestCatalogWithBackup(other.path);
    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(f.path));
    KioskTestAddMachine(db, "mach-mine");
    const std::string my_id = db.GetCatalogId();
    db.Close();
    ASSERT_TRUE(KioskTestCopyFile(KioskDatabase::BackupPathFor(other.path), KioskDatabase::BackupPathFor(f.path)));
    // Damage it where quick_check sees it, but kiosk_meta stays readable: a corrupt index entry
    sqlite3* raw = nullptr;
    ASSERT_EQ(sqlite3_open(f.path.c_str(), &raw), SQLITE_OK);
    ASSERT_EQ(sqlite3_exec(raw, "CREATE INDEX kiosk_test_idx ON machines(id);", nullptr, nullptr, nullptr), SQLITE_OK);
    sqlite3_close(raw);
    ASSERT_EQ(ReadCatalogIdForTest(f.path), my_id);
    ASSERT_TRUE(KioskTestCorruptIndex(f.path, "kiosk_test_idx"));
    ASSERT_NE(KioskTestQuickCheck(f.path), "ok");

    ASSERT_TRUE(db.Open(f.path));
    KioskTestRecoveryLeftovers left{db.GetRecoveryNote()};
    EXPECT_EQ(left.note.kind, KioskDbRecovery::RESET) << "another catalog's backup replaced it";
    EXPECT_FALSE(left.note.damaged_copy.empty()) << "the damaged catalog is kept";
    EXPECT_FALSE(left.note.damaged_backup.empty()) << "the other catalog's backup is kept aside";
    MachineRecord loaded;
    EXPECT_FALSE(db.GetMachine("mach-in-backup", loaded));
    EXPECT_FALSE(db.GetMachine("mach-mine", loaded)) << "a new catalog";
}

// A torn first page (zeroed header) is ours even with no backup to vouch for it
TEST(KioskCatalogRecoveryTest, ZeroedHeaderWithoutABackupIsDamage) {
    KioskTestDbFile f("bak_zeroed");
    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(f.path));
    KioskTestAddMachine(db, "mach-z");
    db.Close();
    ASSERT_FALSE(KioskTestFileExists(KioskDatabase::BackupPathFor(f.path)));
    ASSERT_TRUE(KioskTestOverwrite(f.path, 0, 100, 0));
    ASSERT_TRUE(db.Open(f.path));
    KioskTestRecoveryLeftovers left{db.GetRecoveryNote()};
    EXPECT_EQ(left.note.kind, KioskDbRecovery::RESET);
    EXPECT_TRUE(KioskTestFileExists(left.note.damaged_copy));
}

// The backup may be fine but cannot be checked now (another process holds it): nothing is moved
// or replaced; the session runs on memory and the next start tries again
TEST(KioskCatalogRecoveryTest, BackupThatCannotBeCheckedMovesNothing) {
    KioskTestDbFile f("bak_locked");
    KioskTestCatalogWithBackup(f.path);
    ASSERT_TRUE(KioskTestDamagePage2(f.path));
    const std::string bak = KioskDatabase::BackupPathFor(f.path);
    sqlite3* holder = nullptr;
    ASSERT_EQ(sqlite3_open(bak.c_str(), &holder), SQLITE_OK);
    std::unique_ptr<sqlite3, int (*)(sqlite3*)> holder_guard(holder, sqlite3_close);
    ASSERT_EQ(sqlite3_exec(holder, "BEGIN EXCLUSIVE;", nullptr, nullptr, nullptr), SQLITE_OK);

    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(f.path)); // Waits out the busy timeout, then falls back
    EXPECT_TRUE(db.IsFallbackInMemory());
    EXPECT_EQ(db.GetRecoveryNote().kind, KioskDbRecovery::NONE);
    db.Close();
    sqlite3_exec(holder, "ROLLBACK;", nullptr, nullptr, nullptr);
    holder_guard.reset();
    EXPECT_TRUE(KioskTestFileExists(f.path)) << "the catalog was moved although nothing could replace it";
    EXPECT_NE(KioskTestQuickCheck(f.path), "ok");
    EXPECT_EQ(KioskTestQuickCheck(bak), "ok");
}

TEST(KioskCatalogRecoveryTest, DamagedCatalogWithoutABackupStartsEmpty) {
    KioskTestDbFile f("bak_none");
    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(f.path)); // Created: no backup
    KioskTestAddMachine(db, "mach-lost");
    db.Close();
    ASSERT_FALSE(KioskTestFileExists(KioskDatabase::BackupPathFor(f.path)));
    ASSERT_TRUE(KioskTestDamagePage2(f.path));

    ASSERT_TRUE(db.Open(f.path));
    KioskTestRecoveryLeftovers left{db.GetRecoveryNote()};
    EXPECT_EQ(left.note.kind, KioskDbRecovery::RESET);
    EXPECT_FALSE(db.IsFallbackInMemory());
    MachineRecord loaded;
    EXPECT_FALSE(db.GetMachine("mach-lost", loaded));
    EXPECT_EQ(KioskTestQuickCheck(f.path), "ok");
    EXPECT_TRUE(KioskTestFileExists(left.note.damaged_copy));
    EXPECT_FALSE(KioskTestFileExists(KioskDatabase::BackupPathFor(f.path))) << "an empty catalog is never a backup";
}

TEST(KioskCatalogRecoveryTest, DamagedBackupIsKeptAsideNotRestoredOrOverwritten) {
    KioskTestDbFile f("bak_both_bad");
    KioskTestCatalogWithBackup(f.path);
    const std::string bak = KioskDatabase::BackupPathFor(f.path);
    ASSERT_TRUE(KioskTestDamagePage2(bak));
    ASSERT_TRUE(KioskTestDamagePage2(f.path));
    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(f.path));
    KioskTestRecoveryLeftovers left{db.GetRecoveryNote()};
    EXPECT_EQ(left.note.kind, KioskDbRecovery::RESET);
    EXPECT_EQ(KioskTestQuickCheck(f.path), "ok");
    ASSERT_FALSE(left.note.damaged_backup.empty());
    EXPECT_TRUE(KioskTestFileExists(left.note.damaged_backup)) << "the damaged backup is kept too";
    EXPECT_FALSE(KioskTestFileExists(bak)) << "the new empty catalog did not become the backup";
}

// -kiosk-db pointed at something that is not a catalog (another program's file, an encrypted
// database): left exactly as it is
TEST(KioskCatalogRecoveryTest, AFileThatIsNotACatalogIsLeftAlone) {
    KioskTestDbFile f("not_a_catalog");
    const std::string junk(8192, 'x');
    ASSERT_TRUE(KioskHost::WriteStringToFile(f.path, junk));
    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(f.path));
    EXPECT_TRUE(db.IsFallbackInMemory());
    EXPECT_EQ(db.GetRecoveryNote().kind, KioskDbRecovery::NONE);
    db.Close();
    std::string after;
    ASSERT_TRUE(KioskHost::ReadFileToString(f.path, after, 1 << 20));
    EXPECT_EQ(after, junk);
}

TEST(KioskCatalogRecoveryTest, NoBackupForMemoryReadOnlyOrFallbackCatalogs) {
    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(":memory:"));
    EXPECT_FALSE(KioskTestFileExists(KioskDatabase::BackupPathFor(":memory:")));
    db.Close();

    if (!KioskTestRunningAsRoot()) {
        KioskTestDbFile ro_file("bak_readonly");
        ASSERT_TRUE(db.Open(ro_file.path));
        db.Close();
        {
            KioskTestReadOnlyFile ro(ro_file.path);
            ASSERT_TRUE(db.Open(ro_file.path));
            EXPECT_FALSE(db.IsFallbackInMemory());
            EXPECT_FALSE(KioskTestFileExists(KioskDatabase::BackupPathFor(ro_file.path)));
            db.Close();
        }
    }

    KioskTestDbFile newer("bak_newer");
    ASSERT_TRUE(KioskTestRawExec(newer.path, "CREATE TABLE future_only (x INTEGER); PRAGMA user_version = 99;"));
    ASSERT_TRUE(db.Open(newer.path));
    EXPECT_EQ(db.GetFallbackReason(), KioskDbFallback::NEWER_VERSION);
    EXPECT_EQ(db.GetRecoveryNote().kind, KioskDbRecovery::NONE); // Not damaged: left alone
    EXPECT_FALSE(KioskTestFileExists(KioskDatabase::BackupPathFor(newer.path)));
}

TEST(KioskCatalogRecoveryTest, RecoveryIsAnnouncedOnce) {
    KioskTestDbFile f("bak_toast");
    KioskTestCatalogWithBackup(f.path);
    ASSERT_TRUE(KioskTestDamagePage2(f.path));
    KioskDatabase& db = KioskDatabase::GetInstance();
    KioskManager& mgr = KioskManager::GetInstance();
    struct ShutdownGuard {
        KioskManager& mgr;
        ~ShutdownGuard() { mgr.Shutdown(); }
    } shutdown_guard{mgr};
    auto announcements = [&]() {
        std::vector<KioskNotice> notices;
        KioskNotices::TakeAll(notices);
        int n = 0;
        for (const KioskNotice& notice : notices) {
            if (notice.message.find("restored from the last backup") != std::string::npos) ++n;
        }
        return n;
    };
    announcements(); // Drop anything queued earlier
    ASSERT_TRUE(mgr.Initialize(f.path, ""));
    KioskTestRecoveryLeftovers left{db.GetRecoveryNote()};
    EXPECT_EQ(left.note.kind, KioskDbRecovery::RESTORED_BACKUP);
    EXPECT_EQ(announcements(), 1);
    mgr.Shutdown();
    ASSERT_TRUE(mgr.Initialize(f.path, "")); // The next start finds a sound catalog
    EXPECT_EQ(db.GetRecoveryNote().kind, KioskDbRecovery::NONE);
    EXPECT_EQ(announcements(), 0);
}

// A file from a newer build is never written to: the kiosk runs on memory instead
TEST(KioskSchemaTest, NewerFileIsLeftAlone) {
    KioskTestDbFile f("newer");
    ASSERT_TRUE(KioskTestRawExec(f.path, "CREATE TABLE future_only (x INTEGER); PRAGMA user_version = 99;"));
    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(f.path));
    EXPECT_TRUE(db.IsFallbackInMemory());
    EXPECT_EQ(db.GetFallbackReason(), KioskDbFallback::NEWER_VERSION);
    EXPECT_EQ(db.GetActiveDatabasePath(), ":memory:");
    db.Close();
    EXPECT_EQ(KioskTestRawUserVersion(f.path), 99);
    EXPECT_FALSE(KioskTestRawExec(f.path, "SELECT 1 FROM kiosk_config;")); // Nothing was created
}

// Another connection holds the file briefly (a previous kiosk process still closing it): the
// open waits for it rather than falling back to an empty in-memory library
TEST(KioskSchemaTest, LockedFileWaitsInsteadOfFallingBack) {
    KioskTestDbFile f("locked");
    ASSERT_TRUE(KioskTestRawExec(f.path, "CREATE TABLE lock_probe (x INTEGER);"));
    sqlite3* holder = nullptr;
    const int open_rc = sqlite3_open(f.path.c_str(), &holder);
    std::unique_ptr<sqlite3, int (*)(sqlite3*)> holder_guard(holder, sqlite3_close); // Closed on any exit
    ASSERT_EQ(open_rc, SQLITE_OK);
    ASSERT_EQ(sqlite3_exec(holder, "BEGIN EXCLUSIVE;", nullptr, nullptr, nullptr), SQLITE_OK);
    std::thread releaser([holder]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        sqlite3_exec(holder, "COMMIT;", nullptr, nullptr, nullptr);
    });
    KioskDatabase& db = KioskDatabase::GetInstance();
    const bool opened = db.Open(f.path);
    releaser.join();
    holder_guard.reset();
    ASSERT_TRUE(opened);
    EXPECT_EQ(db.GetActiveDatabasePath(), f.path) << "fell back while the file was briefly locked";
    EXPECT_FALSE(db.IsFallbackInMemory());
}

// A current file needs no write to open, so a read-only catalog still shows its library. One
// that would need migrating cannot be, and falls back saying it is read-only.
TEST(KioskSchemaTest, ReadOnlyFileOpensWhenCurrent) {
    KioskTestDbFile f("readonly");
    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(f.path));
    MachineRecord mach;
    mach.id = "mach-readonly-01";
    mach.display_name = "Read-only 386DX";
    mach.archetype_id = KioskArchetypes::DX_386;
    mach.archetype_tier = 3;
    mach.boot_mode = BootMode::INTEGRATED_DOS;
    ASSERT_TRUE(db.InsertMachine(mach));
    db.Close();
    {
        KioskTestReadOnlyFile ro(f.path);
        ASSERT_TRUE(db.Open(f.path));
        EXPECT_FALSE(db.IsFallbackInMemory()) << KioskDatabase::DescribeFallback(db.GetFallbackReason());
        MachineRecord loaded;
        EXPECT_TRUE(db.GetMachine("mach-readonly-01", loaded));
        db.Close();
    }

    KioskTestDbFile old("readonly_v0");
    ASSERT_TRUE(KioskTestRawExec(old.path, "CREATE TABLE lock_probe (x INTEGER);"));
    {
        KioskTestReadOnlyFile ro(old.path);
        ASSERT_TRUE(db.Open(old.path));
        EXPECT_EQ(db.GetFallbackReason(), KioskDbFallback::READ_ONLY);
        db.Close();
    }
    EXPECT_EQ(KioskTestRawUserVersion(old.path), 0);
}

TEST(KioskSchemaTest, FallbackIsFlaggedAndAnnounced) {
    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(":memory:"));
    EXPECT_FALSE(db.IsFallbackInMemory()); // Asked for memory: not a fallback
    EXPECT_EQ(db.GetFallbackReason(), KioskDbFallback::NONE);

    std::vector<KioskNotice> notices;
    KioskNotices::TakeAll(notices);
    KioskManager& mgr = KioskManager::GetInstance();
    struct ShutdownGuard {
        KioskManager& mgr;
        ~ShutdownGuard() { mgr.Shutdown(); }
    } shutdown_guard{mgr};
    ASSERT_TRUE(mgr.Initialize("/invalid_nonexistent_root_dir_9999/catalog.db", ""));
    EXPECT_TRUE(db.IsFallbackInMemory());
    EXPECT_EQ(db.GetFallbackReason(), KioskDbFallback::CANNOT_OPEN);
    KioskNotices::TakeAll(notices);
    bool announced = false;
    for (const KioskNotice& n : notices) {
        if (n.message.find("won't be saved") != std::string::npos) announced = true;
    }
    EXPECT_TRUE(announced);
    KioskDatabase::GetInstance().Close();
}

TEST_F(KioskDatabaseFixture, SeedDistributions) {
    auto distros = KioskDatabase::GetInstance().GetAllOSDistributions();
    EXPECT_GE(distros.size(), 8U);

    bool found_dos622 = false;
    bool found_win98 = false;
    for (const auto& d : distros) {
        if (d.id == "MSDOS_622") found_dos622 = true;
        if (d.id == "WIN98_SE") found_win98 = true;
    }
    EXPECT_TRUE(found_dos622);
    EXPECT_TRUE(found_win98);

    OSDistributionRecord dos622;
    ASSERT_TRUE(KioskDatabase::GetInstance().GetOSDistribution("MSDOS_622", dos622));
    EXPECT_STREQ("Microsoft MS-DOS 6.22", dos622.display_name.c_str());
    EXPECT_STREQ("MSDOS", dos622.os_family.c_str());
    EXPECT_EQ(3, dos622.min_archetype_tier);
    EXPECT_STREQ("FAT16", dos622.filesystem_type.c_str());
}

TEST_F(KioskDatabaseFixture, MachineCrudOperations) {
    MachineRecord m;
    m.id = "mach-doom-486";
    m.display_name = "1994 Doom Rig";
    m.archetype_id = KioskArchetypes::DX2_486;
    m.archetype_tier = 4;
    m.os_id = "MSDOS_622";
    m.os_installed = true;
    m.boot_mode = BootMode::REAL_HDD_BOOT;
    m.primary_hdd_path = "/storage/machines/doom/hdd_c.img";
    m.primary_hdd_chs = "520,16,63";
    m.custom_conf_overrides = "[render]\naspect=true";

    EXPECT_TRUE(KioskDatabase::GetInstance().InsertMachine(m));

    MachineRecord retrieved;
    ASSERT_TRUE(KioskDatabase::GetInstance().GetMachine("mach-doom-486", retrieved));
    EXPECT_STREQ("1994 Doom Rig", retrieved.display_name.c_str());
    EXPECT_STREQ(KioskArchetypes::DX2_486, retrieved.archetype_id.c_str());
    EXPECT_EQ(4, retrieved.archetype_tier);
    EXPECT_EQ(BootMode::REAL_HDD_BOOT, retrieved.boot_mode);

    // Update
    m.display_name = "1994 Ultimate Doom Rig";
    EXPECT_TRUE(KioskDatabase::GetInstance().UpdateMachine(m));
    ASSERT_TRUE(KioskDatabase::GetInstance().GetMachine("mach-doom-486", retrieved));
    EXPECT_STREQ("1994 Ultimate Doom Rig", retrieved.display_name.c_str());

    // Delete
    EXPECT_TRUE(KioskDatabase::GetInstance().DeleteMachine("mach-doom-486"));
    EXPECT_FALSE(KioskDatabase::GetInstance().GetMachine("mach-doom-486", retrieved));
}

TEST_F(KioskDatabaseFixture, CatalogItemCrudOperations) {
    // Need a parent machine first due to FK constraints
    MachineRecord m;
    m.id = "mach-1";
    m.display_name = "Test Machine";
    m.archetype_id = KioskArchetypes::DX_386;
    m.archetype_tier = 3;
    ASSERT_TRUE(KioskDatabase::GetInstance().InsertMachine(m));

    CatalogItemRecord game;
    game.id = "game-doom2";
    game.machine_id = "mach-1";
    game.item_type = "GAME";
    game.title = "Doom II";
    game.developer = "id Software";
    game.release_year = 1994;
    game.guest_working_dir = "\\DOOM2";
    game.guest_executable = "DOOM2.EXE";
    game.guest_arguments = "-warp 01";
    game.return_on_exit = true;
    game.is_favorite = true;

    EXPECT_TRUE(KioskDatabase::GetInstance().InsertCatalogItem(game));

    CatalogItemRecord app;
    app.id = "app-wp51";
    app.machine_id = "mach-1";
    app.item_type = "APPLICATION";
    app.title = "WordPerfect 5.1";
    app.developer = "WordPerfect Corp";
    app.release_year = 1989;
    app.guest_working_dir = "\\WP51";
    app.guest_executable = "WP.EXE";
    EXPECT_TRUE(KioskDatabase::GetInstance().InsertCatalogItem(app));

    // Query by type
    auto games = KioskDatabase::GetInstance().GetItemsByType("GAME");
    ASSERT_EQ(1U, games.size());
    EXPECT_STREQ("Doom II", games[0].title.c_str());

    auto apps = KioskDatabase::GetInstance().GetItemsByType("APPLICATION");
    ASSERT_EQ(1U, apps.size());
    EXPECT_STREQ("WordPerfect 5.1", apps[0].title.c_str());

    // Play count increment
    EXPECT_TRUE(KioskDatabase::GetInstance().IncrementPlayCount("game-doom2"));
    CatalogItemRecord updated_game;
    ASSERT_TRUE(KioskDatabase::GetInstance().GetItem("game-doom2", updated_game));
    EXPECT_EQ(1, updated_game.play_count);

    // Delete
    EXPECT_TRUE(KioskDatabase::GetInstance().DeleteCatalogItem("game-doom2"));
    EXPECT_FALSE(KioskDatabase::GetInstance().GetItem("game-doom2", updated_game));
}

TEST_F(KioskDatabaseFixture, MediaPoolAndCaddyBindings) {
    MachineRecord m;
    m.id = "mach-monkey";
    m.display_name = "Adventure PC";
    m.archetype_id = KioskArchetypes::AT_286;
    m.archetype_tier = 2;
    ASSERT_TRUE(KioskDatabase::GetInstance().InsertMachine(m));

    MediaPoolRecord disk1;
    disk1.id = "media-mi-1";
    disk1.file_path = "/storage/media/monkey_disk1.img";
    disk1.media_type = "FLOPPY_35_1440K";
    disk1.physical_style = "BEIGE_35";
    disk1.label_title = "Monkey Island Disk 1";
    EXPECT_TRUE(KioskDatabase::GetInstance().InsertMedia(disk1));

    MediaPoolRecord disk2;
    disk2.id = "media-mi-2";
    disk2.file_path = "/storage/media/monkey_disk2.img";
    disk2.media_type = "FLOPPY_35_1440K";
    disk2.physical_style = "BEIGE_35";
    disk2.label_title = "Monkey Island Disk 2";
    EXPECT_TRUE(KioskDatabase::GetInstance().InsertMedia(disk2));

    // Bind to machine caddy
    CaddyBindingRecord b1;
    b1.machine_id = "mach-monkey";
    b1.media_id = "media-mi-1";
    b1.target_drive = "A";
    b1.slot_order = 1;
    EXPECT_TRUE(KioskDatabase::GetInstance().AddCaddyBinding(b1));

    CaddyBindingRecord b2;
    b2.machine_id = "mach-monkey";
    b2.media_id = "media-mi-2";
    b2.target_drive = "A";
    b2.slot_order = 2;
    EXPECT_TRUE(KioskDatabase::GetInstance().AddCaddyBinding(b2));

    auto bindings = KioskDatabase::GetInstance().GetCaddyBindingsForMachine("mach-monkey");
    ASSERT_EQ(2U, bindings.size());
    EXPECT_EQ(1, bindings[0].slot_order);
    EXPECT_STREQ("/storage/media/monkey_disk1.img", bindings[0].resolved_file_path.c_str());
    EXPECT_EQ(2, bindings[1].slot_order);
    EXPECT_STREQ("/storage/media/monkey_disk2.img", bindings[1].resolved_file_path.c_str());

    // Clear
    EXPECT_TRUE(KioskDatabase::GetInstance().ClearCaddyBindingsForMachine("mach-monkey"));
    bindings = KioskDatabase::GetInstance().GetCaddyBindingsForMachine("mach-monkey");
    EXPECT_TRUE(bindings.empty());
}

TEST_F(KioskDatabaseFixture, SoftwareSignatureLookup) {
    SoftwareSignatureRecord sig;
    sig.exec_filename = "DOOM.EXE";
    sig.file_size_bytes = 705500;
    sig.header_crc32 = "A1B2C3D4";
    sig.detected_title = "DOOM v1.9";
    sig.item_type = "GAME";
    sig.recommended_archetype = KioskArchetypes::DX2_486;

    EXPECT_TRUE(KioskDatabase::GetInstance().InsertSoftwareSignature(sig));

    SoftwareSignatureRecord found;
    ASSERT_TRUE(KioskDatabase::GetInstance().FindSoftwareSignature("DOOM.EXE", "A1B2C3D4", found));
    EXPECT_STREQ("DOOM v1.9", found.detected_title.c_str());
    EXPECT_STREQ(KioskArchetypes::DX2_486, found.recommended_archetype.c_str());
}

// ----------------------------------------------------------------------------
// Archetype Engine Tests
// ----------------------------------------------------------------------------

TEST(KioskArchetypeTest, ProfileDefinitions) {
    auto archetypes = ArchetypeManager::GetInstance().GetAllArchetypes();
    ASSERT_EQ(5U, archetypes.size());

    const auto* xt = ArchetypeManager::GetInstance().GetArchetype(KioskArchetypes::XT_8088);
    ASSERT_NE(nullptr, xt);
    EXPECT_EQ(1, xt->tier);
    EXPECT_STREQ("8088", xt->cpu_type.c_str());
    EXPECT_STREQ("cga", xt->machine_type.c_str());
    EXPECT_FALSE(xt->apm_bios);

    const auto* pentium = ArchetypeManager::GetInstance().GetArchetype(KioskArchetypes::PENTIUM_3DFX);
    ASSERT_NE(nullptr, pentium);
    EXPECT_EQ(5, pentium->tier);
    EXPECT_STREQ("pentium_mmx", pentium->cpu_type.c_str());
    EXPECT_TRUE(pentium->voodoo_enabled);
    EXPECT_TRUE(pentium->apm_bios);
    EXPECT_STREQ("1.2", pentium->apm_version.c_str());
}

// Part 24 (§9.2): the archetype wrote "apmversion", a key DOSBox-X does not
// have (the [cpu] setting is "apmbios version"), so the APM version was ignored.
TEST(KioskArchetypeTest, ApmVersionUsesTheDosboxSettingName) {
    for (const auto& a : ArchetypeManager::GetInstance().GetAllArchetypes()) {
        const std::string conf = ArchetypeManager::GetInstance().GenerateArchetypeConfig(a.id);
        EXPECT_EQ(std::string::npos, conf.find("apmversion")) << a.id;
        if (a.apm_bios && !a.apm_version.empty()) {
            EXPECT_NE(std::string::npos, conf.find("apmbios version     = " + a.apm_version + "\n")) << a.id;
        }
    }
}

TEST(KioskArchetypeTest, OSCompatibilityValidation) {
    MachineRecord xt_machine;
    xt_machine.archetype_id = KioskArchetypes::XT_8088;
    xt_machine.archetype_tier = 1;

    MachineRecord pentium_machine;
    pentium_machine.archetype_id = KioskArchetypes::PENTIUM_3DFX;
    pentium_machine.archetype_tier = 5;

    OSDistributionRecord dos1;
    dos1.id = "PC_DOS_110";
    dos1.display_name = "DOS 1.10";
    dos1.os_family = "MSDOS";
    dos1.min_archetype_tier = 1;
    dos1.filesystem_type = "FAT12";

    OSDistributionRecord win98;
    win98.id = "WIN98_SE";
    win98.display_name = "Windows 98 SE";
    win98.os_family = "WIN9X";
    win98.min_archetype_tier = 5;
    win98.filesystem_type = "FAT32";

    std::string reason;
    // DOS 1 on XT -> Valid
    EXPECT_TRUE(ArchetypeManager::GetInstance().ValidateMachineCompatibility(xt_machine, dos1, reason));

    // Win98 on XT -> Rejected
    reason.clear();
    EXPECT_FALSE(ArchetypeManager::GetInstance().ValidateMachineCompatibility(xt_machine, win98, reason));
    EXPECT_FALSE(reason.empty());

    // Win98 on Pentium -> Valid
    reason.clear();
    EXPECT_TRUE(ArchetypeManager::GetInstance().ValidateMachineCompatibility(pentium_machine, win98, reason));
}

// ----------------------------------------------------------------------------
// Configuration Synthesizer Tests
// ----------------------------------------------------------------------------

TEST(KioskSynthesizerTest, SynthesizeRealHddBootConfig) {
    MachineRecord m;
    m.id = "mach-real";
    m.archetype_id = KioskArchetypes::DX2_486;
    m.archetype_tier = 4;
    m.boot_mode = BootMode::REAL_HDD_BOOT;
    m.primary_hdd_path = "C:\\kiosk\\hdd_c.img";
    m.primary_hdd_chs = "520,16,63";

    CaddyBindingRecord b1;
    b1.target_drive = "A";
    b1.slot_order = 1;
    b1.resolved_file_path = "C:\\kiosk\\floppy1.img";

    CaddyBindingRecord b2;
    b2.target_drive = "D";
    b2.slot_order = 1;
    b2.resolved_file_path = "C:\\kiosk\\cdrom.iso";

    std::vector<CaddyBindingRecord> caddy;
    caddy.push_back(b1);
    caddy.push_back(b2);

    std::string conf = ConfigSynthesizer::GetInstance().SynthesizeConfig(m, nullptr, caddy);

    // Verify sections
    EXPECT_NE(std::string::npos, conf.find("[sdl]"));
    EXPECT_NE(std::string::npos, conf.find("output              = openglpp"));
    EXPECT_NE(std::string::npos, conf.find("[cpu]"));
    EXPECT_NE(std::string::npos, conf.find("cputype             = 486"));
    EXPECT_NE(std::string::npos, conf.find("[autoexec]"));
    EXPECT_NE(std::string::npos, conf.find("IMGMOUNT 2 \"C:\\kiosk\\hdd_c.img\" -t hdd -fs none -size 512,63,16,520 -ide 1m"));
    EXPECT_NE(std::string::npos, conf.find("IMGMOUNT 0 \"C:\\kiosk\\floppy1.img\" -t floppy -fs none"));
    EXPECT_NE(std::string::npos, conf.find("IMGMOUNT D \"C:\\kiosk\\cdrom.iso\" -t iso -fs iso -ide 2m"));
    EXPECT_NE(std::string::npos, conf.find("BOOT -l c"));
}

TEST(KioskSynthesizerTest, SynthesizeIntegratedDosConfig) {
    MachineRecord m;
    m.id = "mach-dos";
    m.archetype_id = KioskArchetypes::DX_386;
    m.archetype_tier = 3;
    m.boot_mode = BootMode::INTEGRATED_DOS;

    CatalogItemRecord item;
    item.id = "game-simcity";
    item.title = "SimCity 2000";
    item.host_container_dir = "C:\\games\\sc2000";
    item.guest_working_dir = "\\SC2000";
    item.guest_executable = "SC2000.EXE";
    item.guest_arguments = "";
    item.return_on_exit = true;

    std::string conf = ConfigSynthesizer::GetInstance().SynthesizeConfig(m, &item, {});

    EXPECT_NE(std::string::npos, conf.find("MOUNT C \"C:\\games\\sc2000\""));
    EXPECT_NE(std::string::npos, conf.find("CD \\SC2000"));
    EXPECT_NE(std::string::npos, conf.find("SC2000.EXE"));
    EXPECT_NE(std::string::npos, conf.find("EXIT"));
}

TEST(KioskSynthesizerTest, SynthesizeIntegratedDosWithCaddyAndSpacedExe) {
    MachineRecord m;
    m.id = "mach-dos-caddy";
    m.archetype_id = KioskArchetypes::AT_286;
    m.archetype_tier = 2;
    m.boot_mode = BootMode::INTEGRATED_DOS;

    CatalogItemRecord item;
    item.id = "game-spaced";
    item.title = "Custom Game";
    item.host_container_dir = "C:\\games\\custom";
    item.guest_working_dir = "\\CUSTOM";
    item.guest_executable = "MY GAME.EXE";
    item.guest_arguments = "-v";
    item.return_on_exit = true;

    CaddyBindingRecord b1;
    b1.target_drive = "A";
    b1.slot_order = 1;
    b1.resolved_file_path = "C:\\games\\disk1.img";

    CaddyBindingRecord b2;
    b2.target_drive = "D";
    b2.slot_order = 1;
    b2.resolved_file_path = "C:\\games\\music.iso";

    std::vector<CaddyBindingRecord> caddy;
    caddy.push_back(b1);
    caddy.push_back(b2);

    std::string conf = ConfigSynthesizer::GetInstance().SynthesizeConfig(m, &item, caddy);

    EXPECT_NE(std::string::npos, conf.find("IMGMOUNT A \"C:\\games\\disk1.img\" -t floppy"));
    EXPECT_NE(std::string::npos, conf.find("IMGMOUNT D \"C:\\games\\music.iso\" -t iso"));
    EXPECT_NE(std::string::npos, conf.find("\"C:\\CUSTOM\\MY GAME.EXE\" -v"));
    EXPECT_NE(std::string::npos, conf.find("EXIT"));
}

TEST(KioskSynthesizerTest, LaunchUsesAbsoluteExecutablePath) {
    MachineRecord m;
    m.id = "mach-dos-abs";
    m.archetype_id = KioskArchetypes::DX_386;
    m.boot_mode = BootMode::INTEGRATED_DOS;

    CatalogItemRecord item;
    item.id = "game-abs";
    item.host_container_dir = "C:\\games\\abs";
    item.guest_working_dir = "D:\\";
    item.guest_executable = "SETUP.EXE";

    const std::string conf = ConfigSynthesizer::GetInstance().SynthesizeAutoexec(m, &item, {});
    EXPECT_NE(std::string::npos, conf.find("D:\nD:\\SETUP.EXE\n"));
    EXPECT_EQ(std::string::npos, conf.find("CD "));

    // Bare names from imported confs ("tie") stay launchable, pinned to their directory,
    // and legitimate switches and quoted arguments are emitted verbatim.
    CatalogItemRecord bare = item;
    bare.guest_working_dir = "C:\\TIE\\";
    bare.guest_executable = "TIE";
    bare.guest_arguments = "/S:5 -skill 4 \"a b\"";
    bare.return_on_exit = true;
    const std::string bare_conf = ConfigSynthesizer::GetInstance().SynthesizeAutoexec(m, &bare, {});
    // CALLed (part 24): a bare name may resolve to TIE.BAT, which would never return to EXIT
    EXPECT_NE(std::string::npos, bare_conf.find("C:\nCD \\TIE\nCALL C:\\TIE\\TIE /S:5 -skill 4 \"a b\"\nEXIT\n"));
    EXPECT_EQ(std::string::npos, bare_conf.find("rejected"));
}

TEST(KioskGuestShutdownTest, PendingRequestIsRaisedOnceAndClearable) {
    Kiosk_ClearPendingGuestShutdown();
    EXPECT_NO_THROW(Kiosk_RaisePendingGuestShutdown());

    // Overlay "Quit to Kiosk" posts instead of throwing from inside GFX_Events()
    Kiosk_PostGuestShutdown(KioskShutdownReason::USER_OVERLAY_ABORT);
    bool raised = false;
    try {
        Kiosk_RaisePendingGuestShutdown();
    } catch (const KioskGuestShutdownException& ex) {
        raised = true;
        EXPECT_EQ(KioskShutdownReason::USER_OVERLAY_ABORT, ex.reason);
    }
    EXPECT_TRUE(raised);
    EXPECT_NO_THROW(Kiosk_RaisePendingGuestShutdown());

    // A request left over from a torn-down session is discarded, not raised later
    Kiosk_PostGuestShutdown(KioskShutdownReason::PORT_8900_SHUTDOWN);
    Kiosk_ClearPendingGuestShutdown();
    EXPECT_EQ(KioskShutdownReason::NONE, Kiosk_GetPendingGuestShutdown());
    EXPECT_NO_THROW(Kiosk_RaisePendingGuestShutdown());
}

TEST(KioskSynthesizerTest, HostileImportedFieldsAreNotEmitted) {
    MachineRecord m;
    m.id = "mach-dos-hostile";
    m.archetype_id = KioskArchetypes::DX_386;
    m.boot_mode = BootMode::INTEGRATED_DOS;

    CatalogItemRecord base;
    base.id = "game-hostile";
    base.host_container_dir = "C:\\games\\hostile";
    base.guest_working_dir = "C:\\GAME";
    base.guest_executable = "GAME.EXE";
    base.return_on_exit = true;

    struct Case { const char* name; CatalogItemRecord item; };
    std::vector<Case> cases;
    { CatalogItemRecord it = base; it.guest_arguments = "-x | MOUNT H C:\\"; cases.push_back({"pipe in args", it}); }
    { CatalogItemRecord it = base; it.guest_arguments = "%PATH%"; cases.push_back({"batch expansion", it}); }
    { CatalogItemRecord it = base; it.guest_arguments = "> C:\\OUT.TXT"; cases.push_back({"redirection", it}); }
    { CatalogItemRecord it = base; it.guest_arguments = "\"unbalanced"; cases.push_back({"unbalanced quote", it}); }
    { CatalogItemRecord it = base; it.guest_arguments = "a\nMOUNT H C:\\"; cases.push_back({"newline in args", it}); }
    { CatalogItemRecord it = base; it.guest_working_dir = "C:\\GAME\nMOUNT H C:\\"; cases.push_back({"newline in dir", it}); }
    { CatalogItemRecord it = base; it.guest_working_dir = "C:\\GAME&MOUNT"; cases.push_back({"ampersand in dir", it}); }
    { CatalogItemRecord it = base; it.guest_executable = "Z:\\MOUNT.COM"; cases.push_back({"drive-qualified exe", it}); }
    { CatalogItemRecord it = base; it.guest_executable = "CONFIG -set"; cases.push_back({"extensionless exe with options", it}); }
    { CatalogItemRecord it = base; it.guest_working_dir = "Z:\\"; it.guest_executable = "MOUNT.COM";
      it.guest_arguments = "H /"; cases.push_back({"Z: working drive", it}); }
    { CatalogItemRecord it = base; it.guest_working_dir = "Y:\\"; cases.push_back({"unmounted working drive", it}); }

    for (size_t i = 0; i < cases.size(); ++i) {
        const std::string conf = ConfigSynthesizer::GetInstance().SynthesizeAutoexec(m, &cases[i].item, {});
        EXPECT_EQ(std::string::npos, conf.find("MOUNT H")) << cases[i].name;
        EXPECT_EQ(std::string::npos, conf.find("MOUNT.COM")) << cases[i].name;
        EXPECT_EQ(std::string::npos, conf.find("%PATH%")) << cases[i].name;
        EXPECT_EQ(std::string::npos, conf.find("OUT.TXT")) << cases[i].name;
        EXPECT_EQ(std::string::npos, conf.find("GAME.EXE")) << cases[i].name;
        // A rejected launch returns to the kiosk shell instead of leaving a DOS prompt
        EXPECT_NE(std::string::npos, conf.find("launch command rejected (unsafe characters).\nEXIT\n")) << cases[i].name;
    }

    // Host paths that would break out of the quoted MOUNT/IMGMOUNT argument are dropped.
    CatalogItemRecord quoted = base;
    quoted.host_container_dir = "C:\\games\\x\" & MOUNT H \"C:\\";
    CaddyBindingRecord bad;
    bad.target_drive = "A";
    bad.slot_order = 1;
    bad.resolved_file_path = "C:\\disk%TEMP%.img";
    const std::string conf = ConfigSynthesizer::GetInstance().SynthesizeAutoexec(m, &quoted, {bad});
    EXPECT_EQ(std::string::npos, conf.find("MOUNT C"));
    EXPECT_EQ(std::string::npos, conf.find("IMGMOUNT A"));
    EXPECT_EQ(std::string::npos, conf.find("MOUNT H"));

    // Non-numeric CHS overrides are ignored instead of being spliced into IMGMOUNT.
    MachineRecord hdd;
    hdd.id = "mach-hdd-chs";
    hdd.archetype_id = KioskArchetypes::DX_386;
    hdd.boot_mode = BootMode::REAL_HDD_BOOT;
    hdd.primary_hdd_path = "C:\\kiosk\\hdd_c.img";
    hdd.primary_hdd_chs = "1024,16,63 -ro";
    const std::string hdd_conf = ConfigSynthesizer::GetInstance().SynthesizeAutoexec(hdd, nullptr, {});
    EXPECT_NE(std::string::npos, hdd_conf.find("IMGMOUNT 2 \"C:\\kiosk\\hdd_c.img\" -t hdd -fs none -ide 1m"));
    EXPECT_EQ(std::string::npos, hdd_conf.find("-ro"));
}

TEST(KioskSynthesizerTest, CustomOverridesMerge) {
    MachineRecord m;
    m.id = "mach-override";
    m.archetype_id = KioskArchetypes::XT_8088;
    m.archetype_tier = 1;
    m.boot_mode = BootMode::INTEGRATED_DOS;
    m.custom_conf_overrides = "[custom_section]\nmy_key=my_value";

    std::string conf = ConfigSynthesizer::GetInstance().SynthesizeConfig(m, nullptr, {});
    EXPECT_NE(std::string::npos, conf.find("[custom_section]"));
    EXPECT_NE(std::string::npos, conf.find("my_key=my_value"));
}

TEST(KioskSynthesizerTest, AutoexecInputsDriveUsbMountsWithoutGlobalState) {
    // Pure synthesis: every host fact comes from AutoexecInputs, no DB or USB bridge needed
    MachineRecord m;
    m.id = "mach-pure";
    m.archetype_id = KioskArchetypes::DX_386;
    m.boot_mode = BootMode::INTEGRATED_DOS;
    m.primary_hdd_path = "C:\\Games\\Pure";

    CaddyBindingRecord usb_floppy;
    usb_floppy.media_id = "media-usb-escaped";
    usb_floppy.target_drive = "A";
    usb_floppy.slot_order = 1;
    usb_floppy.resolved_file_path = "C:\\usb\\..\\outside.img";

    CaddyBindingRecord local_cd;
    local_cd.media_id = "media-local-cd";
    local_cd.target_drive = "D";
    local_cd.slot_order = 1;
    local_cd.resolved_file_path = "C:\\Media\\game.iso";

    const std::vector<CaddyBindingRecord> caddy = {usb_floppy, local_cd};

    // Defaults fail closed: unchecked pool media is dropped, a plain path binding still mounts
    CaddyBindingRecord raw_path;
    raw_path.target_drive = "B";
    raw_path.slot_order = 1;
    raw_path.resolved_file_path = "C:\\Media\\raw.img";
    std::vector<CaddyBindingRecord> with_raw = caddy;
    with_raw.push_back(raw_path);
    const std::string unchecked = ConfigSynthesizer::GetInstance().SynthesizeAutoexec(m, nullptr, with_raw);
    EXPECT_EQ(std::string::npos, unchecked.find("IMGMOUNT A"));
    EXPECT_EQ(std::string::npos, unchecked.find("IMGMOUNT D"));
    EXPECT_NE(std::string::npos, unchecked.find("IMGMOUNT B \"C:\\Media\\raw.img\" -t floppy"));
    EXPECT_EQ(std::string::npos, unchecked.find("MOUNT E"));

    // Checked with nothing escaped: everything bound is mounted, no USB DOCUMENTS drive
    AutoexecInputs inputs;
    inputs.usb_containment_checked = true;
    const std::string plain = ConfigSynthesizer::GetInstance().SynthesizeAutoexec(m, nullptr, caddy, inputs);
    EXPECT_NE(std::string::npos, plain.find("IMGMOUNT A \"C:\\usb\\..\\outside.img\" -t floppy"));
    EXPECT_NE(std::string::npos, plain.find("IMGMOUNT D \"C:\\Media\\game.iso\" -t iso"));
    EXPECT_EQ(std::string::npos, plain.find("MOUNT E"));

    // An escaped USB binding is dropped; other bindings are untouched
    inputs.escaped_usb_media_ids.insert("media-usb-escaped");
    inputs.auto_mount_usb_docs = true;
    inputs.usb_documents_dir = "E:\\USB\\DOCUMENTS";
    const std::string filtered = ConfigSynthesizer::GetInstance().SynthesizeAutoexec(m, nullptr, caddy, inputs);
    EXPECT_EQ(std::string::npos, filtered.find("IMGMOUNT A"));
    EXPECT_NE(std::string::npos, filtered.find("IMGMOUNT D \"C:\\Media\\game.iso\" -t iso"));
    EXPECT_NE(std::string::npos, filtered.find("MOUNT E \"E:\\USB\\DOCUMENTS\"\n"));

    // The flag gates the mount, and an unsafe DOCUMENTS path is never emitted
    inputs.auto_mount_usb_docs = false;
    EXPECT_EQ(std::string::npos, ConfigSynthesizer::GetInstance().SynthesizeAutoexec(m, nullptr, caddy, inputs).find("MOUNT E"));
    inputs.auto_mount_usb_docs = true;
    inputs.usb_documents_dir = "E:\\USB\" & MOUNT H \"C:\\";
    EXPECT_EQ(std::string::npos, ConfigSynthesizer::GetInstance().SynthesizeAutoexec(m, nullptr, caddy, inputs).find("MOUNT E"));
    inputs.usb_documents_dir.clear();
    EXPECT_EQ(std::string::npos, ConfigSynthesizer::GetInstance().SynthesizeAutoexec(m, nullptr, caddy, inputs).find("MOUNT E"));

    // REAL_HDD_BOOT: the dispatch floppy and installer boot come from the inputs too
    MachineRecord hdd = m;
    hdd.boot_mode = BootMode::REAL_HDD_BOOT;
    hdd.primary_hdd_path = "C:\\kiosk\\hdd.img";
    AutoexecInputs boot_inputs;
    boot_inputs.usb_containment_checked = true;
    boot_inputs.dispatch_image_path = "C:\\tmp\\kiosk_dispatch.img";
    boot_inputs.boot_installer_media = true;
    const std::string hdd_conf = ConfigSynthesizer::GetInstance().SynthesizeAutoexec(hdd, nullptr, {local_cd}, boot_inputs);
    EXPECT_NE(std::string::npos, hdd_conf.find("IMGMOUNT 1 \"C:\\tmp\\kiosk_dispatch.img\" -t floppy -fs none"));
    EXPECT_NE(std::string::npos, hdd_conf.find("BOOT -el-torito D:"));
    EXPECT_EQ(std::string::npos, hdd_conf.find("MOUNT E")); // USB DOCUMENTS is INTEGRATED_DOS only
}

// Sets an environment variable for one test and restores its previous state
struct KioskTestEnv {
    std::string name;
    bool had = false;
    std::string old;
    KioskTestEnv(const char* n, const char* value) : name(n) {
        const char* prev = std::getenv(n);
        had = prev != nullptr;
        if (had) old = prev;
        Set(value);
    }
    ~KioskTestEnv() { Set(had ? old.c_str() : nullptr); }
    void Set(const char* value) {
#if defined(_WIN32)
        _putenv_s(name.c_str(), value ? value : "");
#else
        if (value) setenv(name.c_str(), value, 1); else unsetenv(name.c_str());
#endif
    }
};

// The appliance's kiosk-data-prepare.sh writes why the data partition is not mounted to a status
// file; the kiosk then says nothing will be saved instead of running on the RAM overlay silently
TEST(KioskHostTest, ApplianceDataNoticeComesFromTheStatusFile) {
    const std::string status = KioskHost::GetSessionDispatchImagePath() + ".data_status";
    KioskTestRemove(status.c_str());
    KioskTestEnv path_env("DOSBOX_KIOSK_DATA_STATUS", status.c_str());
    {
        KioskTestEnv off("DOSBOX_KIOSK_APPLIANCE", nullptr);
        ASSERT_TRUE(KioskHost::WriteStringToFile(status, "e2fsck exit 8\n"));
        EXPECT_EQ(KioskHost::GetApplianceDataNotice(), "") << "only on the appliance";
    }
    KioskTestEnv on("DOSBOX_KIOSK_APPLIANCE", "1");
    EXPECT_EQ(KioskHost::GetApplianceDataNotice(), "e2fsck exit 8");
    KioskTestRemove(status.c_str());
    EXPECT_EQ(KioskHost::GetApplianceDataNotice(), "") << "no file: the partition is mounted";

    ASSERT_TRUE(KioskHost::WriteStringToFile(status, "mount failed\n"));
    std::vector<KioskNotice> notices;
    KioskNotices::TakeAll(notices);
    KioskManager& mgr = KioskManager::GetInstance();
    struct ShutdownGuard {
        KioskManager& mgr;
        ~ShutdownGuard() { mgr.Shutdown(); }
    } shutdown_guard{mgr};
    ASSERT_TRUE(mgr.Initialize(":memory:", ""));
    KioskNotices::TakeAll(notices);
    bool announced = false;
    for (const KioskNotice& n : notices) {
        if (n.message.find("Data partition unavailable (mount failed)") != std::string::npos) announced = true;
    }
    EXPECT_TRUE(announced);
    KioskTestRemove(status.c_str());
}

// After e2fsck -fy repaired the data partition (files may be in lost+found), the kiosk says so
// once per boot, not after every game (the kiosk process restarts after each one)
TEST(KioskHostTest, DataPartitionRepairIsAnnouncedOncePerBoot) {
    const std::string repaired = KioskTestPerProcessPath("data_repaired");
    const std::string marker = KioskTestPerProcessPath("data_repair_announced"); // Same in every session below
    KioskTestRemove(repaired.c_str());
    KioskTestEnv path_env("DOSBOX_KIOSK_DATA_REPAIRED", repaired.c_str());
    KioskTestEnv marker_env("DOSBOX_KIOSK_DATA_REPAIR_MARKER", marker.c_str()); // This process's own
    const std::string no_status = KioskTestPerProcessPath("data_status_absent");
    KioskTestRemove(no_status);
    KioskTestEnv status_env("DOSBOX_KIOSK_DATA_STATUS", no_status.c_str()); // The partition is mounted
    KioskTestEnv on("DOSBOX_KIOSK_APPLIANCE", "1");
    KioskHost::ForgetApplianceDataRepairAnnouncement();
    EXPECT_FALSE(KioskHost::IsApplianceDataRepairPending()) << "no repair this boot";
    ASSERT_TRUE(KioskHost::WriteStringToFile(repaired, ""));
    EXPECT_TRUE(KioskHost::IsApplianceDataRepairPending());

    KioskManager& mgr = KioskManager::GetInstance();
    struct ShutdownGuard {
        KioskManager& mgr;
        ~ShutdownGuard() { mgr.Shutdown(); }
    } shutdown_guard{mgr};
    std::vector<KioskNotice> notices;
    KioskNotices::TakeAll(notices);
    // A session that boots straight into a game: the notice is posted but never taken
    ASSERT_TRUE(mgr.Initialize(":memory:", ""));
    mgr.Shutdown();
    KioskNotices::TakeAll(notices); // Dropped, as a re-exec drops the queue
    EXPECT_TRUE(KioskHost::IsApplianceDataRepairPending()) << "marked announced although never shown";

    // The hub after the game, with another toast on screen: the repair notice waits behind it and
    // stays unclaimed (a re-exec now would drop it), and stays unclaimed when it becomes the
    // active toast but is replaced (a favorite pressed) before a frame draws it
    const std::string repair_text = "Data partition repaired after damage; some files may be lost.";
    KioskUI& ui = KioskUI::GetInstance();
    ASSERT_TRUE(ui.InitializeContext());
    for (int t = 0; t < 6; ++t) ui.TickToasts(1000.0f);
    ui.ShowToast("Library restored from the last backup", 5.0f);
    ASSERT_TRUE(mgr.Initialize(":memory:", ""));
    ui.NewFrame();
    ui.RenderFrame();
    EXPECT_EQ("Library restored from the last backup", ui.GetActiveToastMessage());
    EXPECT_TRUE(KioskHost::IsApplianceDataRepairPending()) << "claimed while still waiting in the queue";
    ui.TickToasts(5.1f);
    EXPECT_EQ(repair_text, ui.GetActiveToastMessage());
    EXPECT_TRUE(KioskHost::IsApplianceDataRepairPending()) << "claimed before a frame drew it";
    ui.ShowToast("Added to Favorites", 3.0f);
    EXPECT_TRUE(KioskHost::IsApplianceDataRepairPending()) << "claimed although replaced unseen";
    for (int t = 0; t < 6; ++t) ui.TickToasts(1000.0f);

    // A fresh UI context (each hub start has one: the manager's shutdown shuts the UI down):
    // ImGui hides a new window for its first frame while it measures it, so that frame does
    // not claim the toast, and a favorite pressed before the next frame leaves it unclaimed
    mgr.Shutdown();
    ASSERT_TRUE(mgr.Initialize(":memory:", ""));
    ASSERT_TRUE(ImGui::FindWindowByName("##KioskToast") == nullptr);
    ui.NewFrame();
    ui.RenderCountdownBanner(10.0f);
    {
        ImGuiWindow* toast = ImGui::FindWindowByName("##KioskToast");
        ASSERT_TRUE(toast != nullptr);
        EXPECT_TRUE(toast->Hidden) << "ImGui showed a new window on its measuring frame";
    }
    ui.RenderFrame();
    EXPECT_EQ(repair_text, ui.GetActiveToastMessage());
    EXPECT_TRUE(KioskHost::IsApplianceDataRepairPending()) << "claimed on a frame that hid it";
    ui.ShowToast("Added to Favorites", 3.0f);
    for (int t = 0; t < 6; ++t) ui.TickToasts(1000.0f);
    EXPECT_TRUE(KioskHost::IsApplianceDataRepairPending());

    // The next hub start (a fresh context again: the manager's shutdown shut the UI down):
    // measured on the first frame, drawn on the second, so claimed then
    mgr.Shutdown();
    ASSERT_TRUE(mgr.Initialize(":memory:", ""));
    for (int frame = 0; frame < 2; ++frame) {
        EXPECT_TRUE(KioskHost::IsApplianceDataRepairPending()) << "claimed before frame " << frame;
        ui.NewFrame();
        ui.RenderCountdownBanner(10.0f);
        ImGuiWindow* toast = ImGui::FindWindowByName("##KioskToast");
        ASSERT_TRUE(toast != nullptr);
        EXPECT_TRUE(toast->Active);
        EXPECT_EQ(frame == 0, toast->Hidden) << "frame " << frame; // Measured, then shown
        ui.RenderFrame();
    }
    EXPECT_EQ(repair_text, ui.GetActiveToastMessage());
    EXPECT_FALSE(KioskHost::IsApplianceDataRepairPending());
    EXPECT_FALSE(KioskHost::MarkApplianceDataRepairAnnounced()) << "claimed only once";
    for (int t = 0; t < 6; ++t) ui.TickToasts(1000.0f);

    // A claim that fails (another session announced it first) is never drawn
    EXPECT_TRUE(ui.QueueToast("claimed elsewhere", 3.0f, []() { return false; }));
    ui.NewFrame();
    ui.RenderCountdownBanner(10.0f);
    {
        ImGuiWindow* toast = ImGui::FindWindowByName("##KioskToast");
        EXPECT_TRUE(toast == nullptr || !toast->Active) << "a toast whose claim failed was drawn";
    }
    ui.RenderFrame();
    EXPECT_EQ("", ui.GetActiveToastMessage());
    mgr.Shutdown();
    ASSERT_TRUE(mgr.Initialize(":memory:", "")); // Another session this boot: no repeat
    KioskNotices::TakeAll(notices);
    for (const KioskNotice& n : notices) EXPECT_EQ(n.message.find("Data partition repaired"), std::string::npos);

    KioskHost::ForgetApplianceDataRepairAnnouncement();
    KioskTestRemove(repaired.c_str());
}

TEST(KioskHostTest, SessionFilesShareOneRuntimeDirectory) {
    const std::string dir = KioskHost::GetSessionRuntimeDir();
    ASSERT_FALSE(dir.empty());
    const std::string dispatch = KioskHost::GetSessionDispatchImagePath();
    const std::string conf = KioskHost::GetSessionConfPath();
    EXPECT_TRUE(KioskHost::PathIsWithin(dispatch, dir));
    EXPECT_TRUE(KioskHost::PathIsWithin(conf, dir));
    EXPECT_NE(dispatch, conf);
    EXPECT_NE(std::string::npos, dispatch.find("kiosk_dispatch"));
    EXPECT_NE(std::string::npos, conf.find("kiosk_session"));
}

// ----------------------------------------------------------------------------
// Phase 2: Kiosk Lifecycle State Machine & Emulation Trapping Tests
// ----------------------------------------------------------------------------

class KioskLifecycleTest : public ::testing::Test {
protected:
    void SetUp() override {
        KioskManager::GetInstance().SetKioskModeActive(true);
        ASSERT_TRUE(KioskManager::GetInstance().Initialize(":memory:", ""));
    }

    void TearDown() override {
        KioskManager::GetInstance().Shutdown();
    }
};

TEST_F(KioskLifecycleTest, BootToCountdownAndWatchdogExpiration) {
    auto& mgr = KioskManager::GetInstance();
    EXPECT_EQ(KioskState::STATE_COUNTDOWN_IDLE, mgr.GetState());
    EXPECT_FLOAT_EQ(30.0f, mgr.GetWatchdogRemainingSec());

    // Advance 10 seconds -> still in countdown
    mgr.UpdateWatchdog(10.0f);
    EXPECT_EQ(KioskState::STATE_COUNTDOWN_IDLE, mgr.GetState());
    EXPECT_FLOAT_EQ(20.0f, mgr.GetWatchdogRemainingSec());

    // Advance remaining 20 seconds -> triggers DEFAULT_DOSBOX -> STATE_SYNTHESIZE_LAUNCH
    mgr.UpdateWatchdog(20.0f);
    EXPECT_FLOAT_EQ(0.0f, mgr.GetWatchdogRemainingSec());
    EXPECT_EQ(KioskState::STATE_SYNTHESIZE_LAUNCH, mgr.GetState());
}

TEST_F(KioskLifecycleTest, WatchdogCancellationOnIntentionalInput) {
    auto& mgr = KioskManager::GetInstance();
    ASSERT_EQ(KioskState::STATE_COUNTDOWN_IDLE, mgr.GetState());

    // Small mouse jitter (< 5px) should be ignored
    SDL_Event jitter;
    memset(&jitter, 0, sizeof(jitter));
    jitter.type = SDL_MOUSEMOTION;
    jitter.motion.xrel = 2;
    jitter.motion.yrel = -3;
    EXPECT_FALSE(KioskManager::IsIntentionalUserInput(jitter));
    EXPECT_FALSE(mgr.HandlePreBootInputEvent(jitter));
    EXPECT_EQ(KioskState::STATE_COUNTDOWN_IDLE, mgr.GetState());

    // Small controller axis deadzone (<= 8000) should be ignored
    SDL_Event stick_noise;
    memset(&stick_noise, 0, sizeof(stick_noise));
    stick_noise.type = SDL_CONTROLLERAXISMOTION;
    stick_noise.caxis.value = 4000;
    EXPECT_FALSE(KioskManager::IsIntentionalUserInput(stick_noise));
    EXPECT_FALSE(mgr.HandlePreBootInputEvent(stick_noise));
    EXPECT_EQ(KioskState::STATE_COUNTDOWN_IDLE, mgr.GetState());

    // Intentional keydown cancels watchdog and transitions to STATE_SHELL_INTERACTIVE
    SDL_Event keydown;
    memset(&keydown, 0, sizeof(keydown));
    keydown.type = SDL_KEYDOWN;
    keydown.key.keysym.sym = SDLK_SPACE;
    EXPECT_TRUE(KioskManager::IsIntentionalUserInput(keydown));
    EXPECT_TRUE(mgr.HandlePreBootInputEvent(keydown));
    EXPECT_EQ(KioskState::STATE_SHELL_INTERACTIVE, mgr.GetState());
}

TEST_F(KioskLifecycleTest, ResolveDefaultBootActions) {
    auto& db = KioskDatabase::GetInstance();
    auto& mgr = KioskManager::GetInstance();

    MachineRecord m1;
    m1.id = "mach-boot-1";
    m1.display_name = "486 Gaming PC";
    m1.archetype_id = KioskArchetypes::DX2_486;
    m1.archetype_tier = 4;
    m1.boot_mode = BootMode::REAL_HDD_BOOT;
    m1.primary_hdd_path = "C:\\kiosk\\hdd.img";
    m1.primary_hdd_chs = "520,16,63";
    m1.last_booted_at = "2026-01-01 12:00:00";
    ASSERT_TRUE(db.InsertMachine(m1));

    CatalogItemRecord item1;
    item1.id = "item-boot-1";
    item1.machine_id = "mach-boot-1";
    item1.item_type = "GAME";
    item1.title = "Heretic";
    item1.host_container_dir = "C:\\games\\heretic";
    item1.guest_working_dir = "\\HERETIC";
    item1.guest_executable = "HERETIC.EXE";
    item1.last_launched_at = "2026-01-02 15:30:00";
    ASSERT_TRUE(db.InsertCatalogItem(item1));

    // 1. SPECIFIC_MACHINE
    KioskConfigRecord cfg;
    ASSERT_TRUE(db.GetConfig(cfg));
    cfg.default_boot_action = "SPECIFIC_MACHINE";
    cfg.default_target_uuid = "mach-boot-1";
    ASSERT_TRUE(db.UpdateConfig(cfg));
    LaunchContext ctx1 = mgr.ResolveDefaultBootContext();
    EXPECT_STREQ("mach-boot-1", ctx1.machine_id.c_str());
    EXPECT_TRUE(ctx1.catalog_item_id.empty());
    EXPECT_TRUE(ctx1.is_real_hdd_boot);

    // 2. SPECIFIC_ITEM
    cfg.default_boot_action = "SPECIFIC_ITEM";
    cfg.default_target_uuid = "item-boot-1";
    ASSERT_TRUE(db.UpdateConfig(cfg));
    LaunchContext ctx2 = mgr.ResolveDefaultBootContext();
    EXPECT_STREQ("mach-boot-1", ctx2.machine_id.c_str());
    EXPECT_STREQ("item-boot-1", ctx2.catalog_item_id.c_str());
    EXPECT_TRUE(ctx2.is_real_hdd_boot);

    // 3. LAST_PLAYED
    cfg.default_boot_action = "LAST_PLAYED";
    cfg.default_target_uuid.clear();
    ASSERT_TRUE(db.UpdateConfig(cfg));
    LaunchContext ctx3 = mgr.ResolveDefaultBootContext();
    EXPECT_STREQ("item-boot-1", ctx3.catalog_item_id.c_str());
    EXPECT_STREQ("mach-boot-1", ctx3.machine_id.c_str());

    // 4. Missing target falls back to DEFAULT_DOSBOX
    cfg.default_boot_action = "SPECIFIC_MACHINE";
    cfg.default_target_uuid = "nonexistent-machine-uuid";
    ASSERT_TRUE(db.UpdateConfig(cfg));
    LaunchContext ctx4 = mgr.ResolveDefaultBootContext();
    EXPECT_TRUE(ctx4.machine_id.empty());
    EXPECT_TRUE(ctx4.catalog_item_id.empty());
    EXPECT_FALSE(ctx4.is_real_hdd_boot);
}

TEST_F(KioskLifecycleTest, SynthesizeLaunchAndTelemetryUpdate) {
    auto& db = KioskDatabase::GetInstance();
    auto& mgr = KioskManager::GetInstance();

    MachineRecord m;
    m.id = "mach-synth-1";
    m.display_name = "386 Test Rig";
    m.archetype_id = KioskArchetypes::DX_386;
    m.archetype_tier = 3;
    m.boot_mode = BootMode::INTEGRATED_DOS;
    ASSERT_TRUE(db.InsertMachine(m));

    CatalogItemRecord item;
    item.id = "item-synth-1";
    item.machine_id = "mach-synth-1";
    item.item_type = "GAME";
    item.title = "Wolfenstein 3D";
    item.host_container_dir = "C:\\games\\wolf3d";
    item.guest_working_dir = "\\WOLF3D";
    item.guest_executable = "WOLF3D.EXE";
    item.return_on_exit = true;
    ASSERT_TRUE(db.InsertCatalogItem(item));

    mgr.CancelWatchdog();
    EXPECT_EQ(KioskState::STATE_SHELL_INTERACTIVE, mgr.GetState());

    ASSERT_TRUE(mgr.RequestLaunchItem("item-synth-1"));
    EXPECT_EQ(KioskState::STATE_SYNTHESIZE_LAUNCH, mgr.GetState());

    std::string synthesized_conf;
    ASSERT_TRUE(mgr.SynthesizeAndPrepareLaunch(synthesized_conf));
    EXPECT_EQ(KioskState::STATE_EMULATION_RUNNING, mgr.GetState());
    EXPECT_NE(std::string::npos, synthesized_conf.find("WOLF3D.EXE"));
    EXPECT_NE(std::string::npos, synthesized_conf.find("EXIT"));

    // Not played yet: DOSBox-X has not loaded the session config
    CatalogItemRecord updated;
    ASSERT_TRUE(db.GetItem("item-synth-1", updated));
    EXPECT_EQ(0, updated.play_count);

    // It loads: counted once, however often it is reported
    mgr.OnSessionConfigLoaded(true);
    mgr.OnSessionConfigLoaded(true);
    ASSERT_TRUE(db.GetItem("item-synth-1", updated));
    EXPECT_EQ(1, updated.play_count);
}

// A launch whose session config DOSBox-X could not read never ran the item
TEST_F(KioskLifecycleTest, PlayCountSkipsALaunchWhoseConfigFailedToLoad) {
    auto& db = KioskDatabase::GetInstance();
    auto& mgr = KioskManager::GetInstance();

    MachineRecord m;
    m.id = "mach-synth-p14";
    m.display_name = "386 Test Rig";
    m.archetype_id = KioskArchetypes::DX_386;
    m.archetype_tier = 3;
    m.boot_mode = BootMode::INTEGRATED_DOS;
    ASSERT_TRUE(db.InsertMachine(m));
    CatalogItemRecord item;
    item.id = "item-synth-p14";
    item.machine_id = m.id;
    item.item_type = "GAME";
    item.title = "Commander Keen";
    item.host_container_dir = "C:\\games\\keen";
    item.guest_working_dir = "\\KEEN";
    item.guest_executable = "KEEN1.EXE";
    item.return_on_exit = true;
    ASSERT_TRUE(db.InsertCatalogItem(item));

    mgr.CancelWatchdog();
    ASSERT_TRUE(mgr.RequestLaunchItem(item.id));
    std::string conf;
    ASSERT_TRUE(mgr.SynthesizeAndPrepareLaunch(conf));
    mgr.OnSessionConfigLoaded(false);
    mgr.OnSessionConfigLoaded(true); // The failed launch is over: nothing left to count
    CatalogItemRecord after;
    ASSERT_TRUE(db.GetItem(item.id, after));
    EXPECT_EQ(0, after.play_count);
}

TEST_F(KioskLifecycleTest, RuntimeOverlayStateTransitions) {
    auto& mgr = KioskManager::GetInstance();

    ASSERT_TRUE(mgr.RequestDefaultDosboxLaunch());
    std::string conf;
    ASSERT_TRUE(mgr.SynthesizeAndPrepareLaunch(conf));
    EXPECT_EQ(KioskState::STATE_EMULATION_RUNNING, mgr.GetState());

    // Enter runtime overlay (F12+D / Guide button)
    mgr.EnterRuntimeOverlay();
    EXPECT_EQ(KioskState::STATE_RUNTIME_OVERLAY, mgr.GetState());

    // Resume emulation
    mgr.ResumeEmulation();
    EXPECT_EQ(KioskState::STATE_EMULATION_RUNNING, mgr.GetState());

    // Re-enter overlay and abort session back to Kiosk Shell
    mgr.EnterRuntimeOverlay();
    EXPECT_EQ(KioskState::STATE_RUNTIME_OVERLAY, mgr.GetState());
    mgr.AbortSessionToShell();
    EXPECT_EQ(KioskState::STATE_SHELL_INTERACTIVE, mgr.GetState());
    EXPECT_EQ(KioskShutdownReason::USER_OVERLAY_ABORT, mgr.GetLastShutdownReason());
    EXPECT_EQ(1, mgr.GetCompletedSessionCount());

    // Subsequent OnGuestShutdown(USER_OVERLAY_ABORT) from the SDL exception catch handler is a no-op
    mgr.OnGuestShutdown(KioskShutdownReason::USER_OVERLAY_ABORT);
    EXPECT_EQ(1, mgr.GetCompletedSessionCount());
}

TEST_F(KioskLifecycleTest, Port8900ShutdownSequenceAndGuestTrap) {
    auto& mgr = KioskManager::GetInstance();
    ASSERT_TRUE(mgr.RequestDefaultDosboxLaunch());
    std::string conf;
    ASSERT_TRUE(mgr.SynthesizeAndPrepareLaunch(conf));
    EXPECT_EQ(KioskState::STATE_EMULATION_RUNNING, mgr.GetState());

    Kiosk_ResetPort8900State();
    Kiosk_ClearPendingGuestShutdown();

    // Partial or mismatched write should not throw
    EXPECT_NO_THROW({
        bochs_port_8900_write(0x8900, 'S', 1);
        bochs_port_8900_write(0x8900, 'h', 1);
        bochs_port_8900_write(0x8900, 'X', 1);
    });

    EXPECT_EQ(KioskShutdownReason::NONE, Kiosk_GetPendingGuestShutdown());

    // Complete "Shutdown" sequence on port 0x8900 must NOT throw (the handler can be
    // called from dynamic-core generated code); it posts a deferred request instead.
    const char* seq = "Shutdown";
    EXPECT_NO_THROW({
        for (size_t i = 0; seq[i] != '\0'; ++i) {
            bochs_port_8900_write(0x8900, static_cast<Bitu>(seq[i]), 1);
        }
    });
    EXPECT_EQ(KioskShutdownReason::PORT_8900_SHUTDOWN, Kiosk_GetPendingGuestShutdown());

    // normal_loop() raises the posted request from a safe frame, clearing it.
    bool caught_shutdown = false;
    try {
        Kiosk_RaisePendingGuestShutdown();
    } catch (const KioskGuestShutdownException& ex) {
        caught_shutdown = true;
        EXPECT_EQ(KioskShutdownReason::PORT_8900_SHUTDOWN, ex.reason);
        mgr.OnGuestShutdown(ex.reason);
    }

    EXPECT_TRUE(caught_shutdown);
    EXPECT_EQ(KioskShutdownReason::NONE, Kiosk_GetPendingGuestShutdown());
    EXPECT_NO_THROW(Kiosk_RaisePendingGuestShutdown());
    EXPECT_EQ(KioskState::STATE_SHELL_INTERACTIVE, mgr.GetState());
    EXPECT_EQ(KioskShutdownReason::PORT_8900_SHUTDOWN, mgr.GetLastShutdownReason());
    EXPECT_EQ(1, mgr.GetCompletedSessionCount());
}

TEST_F(KioskDatabaseFixture, SchemaCheckConstraintsRejectInvalidEnums) {
    auto& db = KioskDatabase::GetInstance();

    // 1. Invalid machine archetype_id should fail CHECK constraint
    MachineRecord bad_mach;
    bad_mach.id = "mach-bad-arch";
    bad_mach.display_name = "Bad Archetype Machine";
    bad_mach.archetype_id = "INVALID_ARCHETYPE_XYZ";
    bad_mach.archetype_tier = 3;
    EXPECT_FALSE(db.InsertMachine(bad_mach));

    // Insert a valid machine for FK tests
    MachineRecord valid_mach;
    valid_mach.id = "mach-valid-arch";
    valid_mach.display_name = "Valid 486";
    valid_mach.archetype_id = KioskArchetypes::DX2_486;
    valid_mach.archetype_tier = 4;
    ASSERT_TRUE(db.InsertMachine(valid_mach));

    // 2. Invalid catalog_items.launch_mechanism should fail CHECK constraint
    CatalogItemRecord bad_item;
    bad_item.id = "item-bad-launch";
    bad_item.machine_id = "mach-valid-arch";
    bad_item.item_type = "GAME";
    bad_item.title = "Bad Launch Game";
    bad_item.guest_working_dir = "\\GAME";
    bad_item.guest_executable = "GAME.EXE";
    bad_item.launch_mechanism = static_cast<LaunchMechanism>(99); // Out of range: no valid TEXT value
    EXPECT_FALSE(db.InsertCatalogItem(bad_item));

    // 3. Invalid media_pool.media_type / physical_style / label_font_style should fail CHECK constraint
    MediaPoolRecord bad_media = {};
    bad_media.id = "media-bad-type";
    bad_media.file_path = "/storage/bad.img";
    bad_media.media_type = "LASERDISC_12INCH";
    bad_media.physical_style = "BEIGE_35";
    bad_media.label_font_style = "DOT_MATRIX";
    bad_media.label_title = "Bad Media";
    EXPECT_FALSE(db.InsertMedia(bad_media));

    bad_media.media_type = "FLOPPY_35_1440K";
    bad_media.physical_style = "NEON_PINK";
    EXPECT_FALSE(db.InsertMedia(bad_media));

    bad_media.physical_style = "BEIGE_35";
    bad_media.label_font_style = "COMIC_SANS";
    EXPECT_FALSE(db.InsertMedia(bad_media));
}

TEST(KioskSkipCountdownTest, SkipCountdownTransitionsDirectlyToShellInteractive) {
    auto& mgr = KioskManager::GetInstance();
    mgr.SetKioskModeActive(true);
    mgr.SetSkipCountdown(true);
    ASSERT_TRUE(mgr.Initialize(":memory:", ""));

    EXPECT_EQ(KioskState::STATE_SHELL_INTERACTIVE, mgr.GetState());
    EXPECT_FLOAT_EQ(0.0f, mgr.GetWatchdogRemainingSec());

    mgr.Shutdown();
}

// ----------------------------------------------------------------------------
// Phase 3: Ephemeral Boot Injector & Guest Return Mechanism Tests
// ----------------------------------------------------------------------------

TEST(KioskBootInjectorTest, KioskExtComBinaryLayoutAndPort8900Execution) {
    EXPECT_EQ(57U, KIOSKEXT_COM_SIZE);

    // 1. Stage 1: DOS Disk Reset (Flush File Buffers): MOV AH, 0Dh; INT 21h
    EXPECT_EQ(0xB4, KIOSKEXT_COM_BYTES[0]);
    EXPECT_EQ(0x0D, KIOSKEXT_COM_BYTES[1]);
    EXPECT_EQ(0xCD, KIOSKEXT_COM_BYTES[2]);
    EXPECT_EQ(0x21, KIOSKEXT_COM_BYTES[3]);

    // 2. Stage 2: APM Real-Mode Connect (0x0104) & JC +0x15 (0x010B -> 0x0122 / index 34)
    EXPECT_EQ(0xB8, KIOSKEXT_COM_BYTES[4]);
    EXPECT_EQ(0x01, KIOSKEXT_COM_BYTES[5]);
    EXPECT_EQ(0x53, KIOSKEXT_COM_BYTES[6]);
    EXPECT_EQ(0x72, KIOSKEXT_COM_BYTES[11]);
    EXPECT_EQ(0x15, KIOSKEXT_COM_BYTES[12]); // Next IP 0x010D + 0x15 = 0x0122 (index 34)

    // 3. Stage 3: Fallback at offset 0x22 (index 34): MOV DX, 8900h; MOV SI, 0131h ("Shutdown"); MOV CX, 8
    EXPECT_EQ(0xBA, KIOSKEXT_COM_BYTES[34]);
    EXPECT_EQ(0x00, KIOSKEXT_COM_BYTES[35]);
    EXPECT_EQ(0x89, KIOSKEXT_COM_BYTES[36]);
    EXPECT_EQ(0xBE, KIOSKEXT_COM_BYTES[37]);
    EXPECT_EQ(0x31, KIOSKEXT_COM_BYTES[38]);
    EXPECT_EQ(0x01, KIOSKEXT_COM_BYTES[39]);
    EXPECT_EQ(0xB9, KIOSKEXT_COM_BYTES[40]);
    EXPECT_EQ(0x08, KIOSKEXT_COM_BYTES[41]);
    EXPECT_EQ(0x00, KIOSKEXT_COM_BYTES[42]);

    // 4. RET at offset 48 (0x0130) and "Shutdown" (8 bytes) at offset 49..56 (0x0131..0x0138)
    EXPECT_EQ(0xC3, KIOSKEXT_COM_BYTES[48]);
    EXPECT_EQ(0, memcmp(&KIOSKEXT_COM_BYTES[49], "Shutdown", 8));

    // 4. Simulate the fallback OUT DX, AL loop feeding bytes from offset 49..56 to port 0x8900
    auto& mgr = KioskManager::GetInstance();
    mgr.SetKioskModeActive(true);
    ASSERT_TRUE(mgr.Initialize(":memory:", ""));
    ASSERT_TRUE(mgr.RequestDefaultDosboxLaunch());
    std::string conf;
    ASSERT_TRUE(mgr.SynthesizeAndPrepareLaunch(conf));

    Kiosk_ResetPort8900State();
    Kiosk_ClearPendingGuestShutdown();
    bool trapped = false;
    try {
        for (size_t i = 0; i < 8; ++i) {
            bochs_port_8900_write(0x8900, KIOSKEXT_COM_BYTES[49 + i], 1);
        }
        Kiosk_RaisePendingGuestShutdown();
    } catch (const KioskGuestShutdownException& ex) {
        trapped = true;
        EXPECT_EQ(KioskShutdownReason::PORT_8900_SHUTDOWN, ex.reason);
    }
    EXPECT_TRUE(trapped);
    mgr.Shutdown();
}

// Part 24 (§9.2): the hook lines are '@'-prefixed so a guest AUTOEXEC without @ECHO OFF
// (usual for Win9x) does not echo them at boot; a hook written by an older kiosk is
// upgraded in place, never doubled.
TEST(KioskBootInjectorTest, AutoexecHookLinesDoNotEchoAndOldHooksAreUpgraded) {
    const std::string block = BootInjector::GetAutoexecHookBlock();
    EXPECT_EQ(std::string("@REM --- DOSBOX-X KIOSK DISPATCH HOOK (DO NOT REMOVE) ---\r\n"
                          "@IF EXIST B:\\KIOSKGO.BAT CALL B:\\KIOSKGO.BAT\r\n"), block);

    const std::string old_hook = "PROMPT $P$G\r\n"
                                 "REM --- DOSBOX-X KIOSK DISPATCH HOOK (DO NOT REMOVE) ---\r\n"
                                 "IF EXIST B:\\KIOSKGO.BAT CALL B:\\KIOSKGO.BAT\r\n"
                                 "WIN\r\n";
    const std::string upgraded = BootInjector::InjectAutoexecHookToString(old_hook);
    EXPECT_EQ("PROMPT $P$G\r\n" + block + "WIN\r\n", upgraded);
    EXPECT_EQ(upgraded, BootInjector::InjectAutoexecHookToString(upgraded));

    // A user's own line that merely mentions the dispatch batch file is left as it is.
    const std::string custom = "if exist b:\\kioskgo.bat echo dispatch ready\r\n";
    EXPECT_EQ(custom, BootInjector::InjectAutoexecHookToString(custom));

    // The upgrade reaches the disk: an image with the old hook is rewritten once.
    std::vector<DispatchFileEntry> seed_files;
    DispatchFileEntry autoexec_entry;
    autoexec_entry.filename_8_3 = "AUTOEXEC.BAT";
    autoexec_entry.data.assign(old_hook.begin(), old_hook.end());
    seed_files.push_back(autoexec_entry);
    std::vector<uint8_t> disk_img;
    ASSERT_TRUE(BootInjector::GetInstance().BuildFat12ImageInMemory(seed_files, disk_img));
    const std::string hdd = KioskHost::GetSessionDispatchImagePath() + ".hook_upgrade_test.img";
    {
        KioskTestOfstream ofs(hdd.c_str(), std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(ofs.is_open());
        ofs.write(reinterpret_cast<const char*>(disk_img.data()), static_cast<std::streamsize>(disk_img.size()));
    }
    EXPECT_TRUE(BootInjector::GetInstance().EnsureOneTimeAutoexecHook(hdd));
    std::vector<uint8_t> img_after;
    {
        KioskTestIfstream ifs(hdd.c_str(), std::ios::binary);
        ASSERT_TRUE(ifs.is_open());
        img_after.assign((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    }
    std::vector<uint8_t> autoexec_after;
    ASSERT_TRUE(BootInjector::GetInstance().ReadFileFromFat12Image(img_after, "AUTOEXEC.BAT", autoexec_after));
    EXPECT_EQ(upgraded, std::string(autoexec_after.begin(), autoexec_after.end()));
    KioskTestRemove(hdd.c_str());
}

// PR #32 review: the '@' upgrade adds two bytes. On a full volume a 512-byte AUTOEXEC.BAT then
// needs a cluster there is no room for, and the failed write cancelled the launch, though the
// old hook still dispatches. A working hook that cannot be upgraded is kept and the launch goes on.
TEST(KioskBootInjectorTest, AHookUpgradeThatDoesNotFitKeepsTheOldHook) {
    std::string old_hook = "REM --- DOSBOX-X KIOSK DISPATCH HOOK (DO NOT REMOVE) ---\r\n"
                           "IF EXIST B:\\KIOSKGO.BAT CALL B:\\KIOSKGO.BAT\r\n";
    const size_t pad = 512 - old_hook.size() - 6; // "REM " + padding + CRLF fills one cluster
    old_hook += "REM " + std::string(pad, 'x') + "\r\n";
    ASSERT_EQ(512u, old_hook.size());

    // A 1.44 MB floppy: 2847 one-sector data clusters. AUTOEXEC.BAT takes one, FILL.BIN the rest.
    DispatchFileEntry autoexec_entry;
    autoexec_entry.filename_8_3 = "AUTOEXEC.BAT";
    autoexec_entry.data.assign(old_hook.begin(), old_hook.end());
    DispatchFileEntry filler;
    filler.filename_8_3 = "FILL.BIN";
    filler.data.assign(2846u * 512u, 0xE5);
    std::vector<uint8_t> disk_img;
    ASSERT_TRUE(BootInjector::GetInstance().BuildFat12ImageInMemory({autoexec_entry, filler}, disk_img));
    const std::string hdd = KioskHost::GetSessionDispatchImagePath() + ".hook_full_test.img";
    {
        KioskTestOfstream ofs(hdd.c_str(), std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(ofs.is_open());
        ofs.write(reinterpret_cast<const char*>(disk_img.data()), static_cast<std::streamsize>(disk_img.size()));
    }

    EXPECT_TRUE(BootInjector::GetInstance().EnsureOneTimeAutoexecHook(hdd));
    std::vector<uint8_t> img_after;
    {
        KioskTestIfstream ifs(hdd.c_str(), std::ios::binary);
        ASSERT_TRUE(ifs.is_open());
        img_after.assign((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    }
    std::vector<uint8_t> autoexec_after;
    ASSERT_TRUE(BootInjector::GetInstance().ReadFileFromFat12Image(img_after, "AUTOEXEC.BAT", autoexec_after));
    EXPECT_EQ(old_hook, std::string(autoexec_after.begin(), autoexec_after.end()));
    KioskTestRemove(hdd.c_str());
}

// Part 24 (§9.2): a title launched through a .BAT never came back. DOS chains to a batch file
// run from another batch file (the [autoexec] section, KIOSKGO.BAT), so the EXIT or
// B:\KIOSKEXT.COM after it never ran and the user was left at a prompt. Batch titles are CALLed.
TEST(KioskBootInjectorTest, BatchTitlesAreCalledSoTheReturnRuns) {
    CatalogItemRecord item;
    item.id = "item-bat";
    item.guest_working_dir = "C:\\GAMES\\RUNME";
    item.guest_executable = "Start.Bat";
    item.return_on_exit = true;

    item.launch_mechanism = LaunchMechanism::DOS_AUTOEXEC_INJECT;
    MachineRecord hdd_machine;
    const std::string go = BootInjector::GetInstance().SynthesizeKioskGoBat(hdd_machine, item);
    EXPECT_NE(std::string::npos, go.find("CALL Start.Bat\r\nB:\\KIOSKEXT.COM\r\n")) << go;

    item.guest_executable = "GO"; // A bare name may resolve to GO.BAT: CALL works for programs too
    EXPECT_NE(std::string::npos,
              BootInjector::GetInstance().SynthesizeKioskGoBat(hdd_machine, item).find("\r\nCALL GO\r\nB:\\KIOSKEXT.COM\r\n"));

    item.guest_executable = "GAME.EXE"; // Programs run directly, as before
    EXPECT_NE(std::string::npos,
              BootInjector::GetInstance().SynthesizeKioskGoBat(hdd_machine, item).find("\r\nGAME.EXE\r\nB:\\KIOSKEXT.COM\r\n"));

    item.guest_executable = "START.BAT";
    item.launch_mechanism = LaunchMechanism::INTEGRATED_AUTOEXEC;
    MachineRecord m;
    m.id = "mach-bat";
    m.archetype_id = KioskArchetypes::DX_386;
    m.archetype_tier = 3;
    m.boot_mode = BootMode::INTEGRATED_DOS;
    item.host_container_dir = "C:\\kiosk\\containers\\bat";
    AutoexecInputs in;
    in.usb_containment_checked = true;
    const std::string ax = ConfigSynthesizer::GetInstance().SynthesizeAutoexec(m, &item, {}, in);
    EXPECT_NE(std::string::npos, ax.find("CALL C:\\GAMES\\RUNME\\START.BAT\nEXIT\n")) << ax;
}

TEST(KioskBootInjectorTest, OneTimeAutoexecHookIdempotency) {
    // 1. In-memory string helper idempotency
    std::string original = "@ECHO OFF\r\nPATH C:\\DOS;C:\\UTILS\r\n";
    std::string first_pass = BootInjector::InjectAutoexecHookToString(original);
    EXPECT_NE(std::string::npos, first_pass.find("IF EXIST B:\\KIOSKGO.BAT CALL B:\\KIOSKGO.BAT\r\n"));

    std::string second_pass = BootInjector::InjectAutoexecHookToString(first_pass);
    EXPECT_EQ(first_pass, second_pass);

    // 2. Raw FAT12 disk image inspection & mutation via EnsureOneTimeAutoexecHook
    std::vector<DispatchFileEntry> seed_files;
    DispatchFileEntry autoexec_entry;
    autoexec_entry.filename_8_3 = "AUTOEXEC.BAT";
    const std::string seed_autoexec = "@ECHO OFF\r\nPROMPT $P$G\r\n";
    autoexec_entry.data.assign(seed_autoexec.begin(), seed_autoexec.end());
    seed_files.push_back(autoexec_entry);

    std::vector<uint8_t> disk_img;
    ASSERT_TRUE(BootInjector::GetInstance().BuildFat12ImageInMemory(seed_files, disk_img));

    const std::string temp_hdd_path = KioskHost::GetSessionDispatchImagePath() + ".autoexec_test.img";
    {
        KioskTestOfstream ofs(temp_hdd_path.c_str(), std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(ofs.is_open());
        ofs.write(reinterpret_cast<const char*>(disk_img.data()), static_cast<std::streamsize>(disk_img.size()));
    }

    // First call injects the hook into AUTOEXEC.BAT inside the raw FAT12 image
    EXPECT_TRUE(BootInjector::GetInstance().EnsureOneTimeAutoexecHook(temp_hdd_path));

    // Read image back and verify AUTOEXEC.BAT contains the hook
    std::vector<uint8_t> modified_img;
    {
        KioskTestIfstream ifs(temp_hdd_path.c_str(), std::ios::binary);
        ASSERT_TRUE(ifs.is_open());
        modified_img.assign((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    }
    std::vector<uint8_t> autoexec_after_first;
    ASSERT_TRUE(BootInjector::GetInstance().ReadFileFromFat12Image(modified_img, "AUTOEXEC.BAT", autoexec_after_first));
    std::string content_first(autoexec_after_first.begin(), autoexec_after_first.end());
    EXPECT_NE(std::string::npos, content_first.find("IF EXIST B:\\KIOSKGO.BAT CALL B:\\KIOSKGO.BAT\r\n"));

    // Second call is a no-op and produces identical AUTOEXEC.BAT content
    EXPECT_TRUE(BootInjector::GetInstance().EnsureOneTimeAutoexecHook(temp_hdd_path));
    {
        KioskTestIfstream ifs(temp_hdd_path.c_str(), std::ios::binary);
        ASSERT_TRUE(ifs.is_open());
        modified_img.assign((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    }
    std::vector<uint8_t> autoexec_after_second;
    ASSERT_TRUE(BootInjector::GetInstance().ReadFileFromFat12Image(modified_img, "AUTOEXEC.BAT", autoexec_after_second));
    std::string content_second(autoexec_after_second.begin(), autoexec_after_second.end());
    EXPECT_EQ(content_first, content_second);

    KioskTestRemove(temp_hdd_path.c_str());
}

TEST(KioskBootInjectorTest, SynthesizeKioskGoBatForDosAndWin9x) {
    MachineRecord m;
    m.id = "mach-go";
    m.archetype_id = KioskArchetypes::DX2_486;
    m.archetype_tier = 4;
    m.boot_mode = BootMode::REAL_HDD_BOOT;

    // 1. Standard DOS game on C: with return_on_exit = true
    CatalogItemRecord dos_game;
    dos_game.guest_working_dir = "\\DOOM2";
    dos_game.guest_executable = "DOOM2.EXE";
    dos_game.guest_arguments = "-skill 4";
    dos_game.launch_mechanism = LaunchMechanism::DOS_AUTOEXEC_INJECT;
    dos_game.return_on_exit = true;

    std::string bat_dos = BootInjector::GetInstance().SynthesizeKioskGoBat(m, dos_game);
    EXPECT_NE(std::string::npos, bat_dos.find("C:\r\n"));
    EXPECT_NE(std::string::npos, bat_dos.find("CD \\DOOM2\r\n"));
    EXPECT_NE(std::string::npos, bat_dos.find("DOOM2.EXE -skill 4\r\n"));
    EXPECT_NE(std::string::npos, bat_dos.find("B:\\KIOSKEXT.COM\r\n"));

    // 2. Game located on CD-ROM drive D: with return_on_exit = false
    CatalogItemRecord cd_game;
    cd_game.guest_working_dir = "D:\\MYST";
    cd_game.guest_executable = "MYST.EXE";
    cd_game.launch_mechanism = LaunchMechanism::DOS_AUTOEXEC_INJECT;
    cd_game.return_on_exit = false;

    std::string bat_cd = BootInjector::GetInstance().SynthesizeKioskGoBat(m, cd_game);
    EXPECT_NE(std::string::npos, bat_cd.find("D:\r\n"));
    EXPECT_NE(std::string::npos, bat_cd.find("CD \\MYST\r\n"));
    EXPECT_EQ(std::string::npos, bat_cd.find("KIOSKEXT.COM"));

    // 3. Windows 3.x / Windows 9x hook uses C:\WINDOWS\WIN.COM without mutating SYSTEM.INI
    CatalogItemRecord win_app;
    win_app.guest_working_dir = "C:\\WINAPPS\\OFFICE";
    win_app.guest_executable = "WINWORD.EXE";
    win_app.guest_arguments = "README.DOC";
    win_app.launch_mechanism = LaunchMechanism::WIN3X_PROGMAN_HOOK;
    win_app.return_on_exit = true;

    std::string bat_win = BootInjector::GetInstance().SynthesizeKioskGoBat(m, win_app);
    EXPECT_NE(std::string::npos, bat_win.find("C:\r\n"));
    EXPECT_NE(std::string::npos, bat_win.find("CD \\WINAPPS\\OFFICE\r\n"));
    EXPECT_NE(std::string::npos, bat_win.find("C:\\WINDOWS\\WIN.COM WINWORD.EXE README.DOC\r\n"));
    EXPECT_NE(std::string::npos, bat_win.find("B:\\KIOSKEXT.COM\r\n"));
}

TEST(KioskBootInjectorTest, Fat12DispatchImageSynthesisAndFileReadback) {
    MachineRecord m;
    m.id = "mach-fat12";
    m.archetype_id = KioskArchetypes::DX2_486;
    m.archetype_tier = 4;
    m.boot_mode = BootMode::REAL_HDD_BOOT;

    CatalogItemRecord item;
    item.id = "item-fat12";
    item.machine_id = "mach-fat12";
    item.title = "Descent";
    item.guest_working_dir = "\\DESCENT";
    item.guest_executable = "DESCENT.EXE";
    item.launch_mechanism = LaunchMechanism::DOS_AUTOEXEC_INJECT;
    item.return_on_exit = true;

    const std::string img_path = KioskHost::GetSessionDispatchImagePath() + ".fat12_test.img";
    ASSERT_TRUE(BootInjector::GetInstance().BuildDispatchVolume(img_path, m, item));

    std::vector<uint8_t> image_bytes;
    {
        KioskTestIfstream ifs(img_path.c_str(), std::ios::binary);
        ASSERT_TRUE(ifs.is_open());
        image_bytes.assign((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    }

    // Verify 1.44 MB floppy size (2880 sectors * 512 bytes = 1,474,560 bytes) and boot signature 0x55 0xAA
    ASSERT_EQ(1474560U, image_bytes.size());
    EXPECT_EQ(0x55, image_bytes[510]);
    EXPECT_EQ(0xAA, image_bytes[511]);

    // Verify KIOSKEXT.COM readback matches KIOSKEXT_COM_BYTES byte-for-byte
    std::vector<uint8_t> ext_bytes;
    ASSERT_TRUE(BootInjector::GetInstance().ReadFileFromFat12Image(image_bytes, "KIOSKEXT.COM", ext_bytes));
    ASSERT_EQ(KIOSKEXT_COM_SIZE, ext_bytes.size());
    EXPECT_EQ(0, memcmp(ext_bytes.data(), KIOSKEXT_COM_BYTES, KIOSKEXT_COM_SIZE));

    // Verify KIOSKGO.BAT readback contains synthesized launch commands
    std::vector<uint8_t> bat_bytes;
    ASSERT_TRUE(BootInjector::GetInstance().ReadFileFromFat12Image(image_bytes, "KIOSKGO.BAT", bat_bytes));
    std::string bat_str(bat_bytes.begin(), bat_bytes.end());
    EXPECT_NE(std::string::npos, bat_str.find("CD \\DESCENT\r\n"));
    EXPECT_NE(std::string::npos, bat_str.find("DESCENT.EXE\r\n"));
    EXPECT_NE(std::string::npos, bat_str.find("B:\\KIOSKEXT.COM\r\n"));

    BootInjector::GetInstance().CleanupDispatchVolume(img_path);
}

TEST(KioskBootInjectorTest, RealHddCarouselLaunchMountsDispatchOnFloppyBAndPreservesCdRomD) {
    auto& db = KioskDatabase::GetInstance();
    auto& mgr = KioskManager::GetInstance();
    mgr.SetKioskModeActive(true);
    ASSERT_TRUE(mgr.Initialize(":memory:", ""));

    // Create a minimal valid FAT12 HDD image so EnsureOneTimeAutoexecHook succeeds
    std::vector<DispatchFileEntry> hdd_files;
    DispatchFileEntry autoexec_file;
    autoexec_file.filename_8_3 = "AUTOEXEC.BAT";
    const std::string autoexec_init = "@ECHO OFF\r\n";
    autoexec_file.data.assign(autoexec_init.begin(), autoexec_init.end());
    hdd_files.push_back(autoexec_file);

    std::vector<uint8_t> hdd_img;
    ASSERT_TRUE(BootInjector::GetInstance().BuildFat12ImageInMemory(hdd_files, hdd_img));
    const std::string temp_hdd = KioskHost::GetSessionDispatchImagePath() + ".mode_a_hdd.img";
    {
        KioskTestOfstream ofs(temp_hdd.c_str(), std::ios::binary | std::ios::trunc);
        ofs.write(reinterpret_cast<const char*>(hdd_img.data()), static_cast<std::streamsize>(hdd_img.size()));
    }

    MachineRecord m;
    m.id = "mach-mode-a";
    m.display_name = "486 CD-ROM Rig";
    m.archetype_id = KioskArchetypes::DX2_486;
    m.archetype_tier = 4;
    m.boot_mode = BootMode::REAL_HDD_BOOT;
    m.primary_hdd_path = temp_hdd;
    m.primary_hdd_chs = "520,16,63";
    ASSERT_TRUE(db.InsertMachine(m));

    MediaPoolRecord iso;
    iso.id = "media-mode-a-iso";
    iso.file_path = "C:\\kiosk\\game_cd.iso";
    iso.media_type = "CDROM_ISO";
    iso.physical_style = "JEWEL_CD";
    iso.label_font_style = "PRINTED_OEM";
    iso.label_title = "Game CD";
    ASSERT_TRUE(db.InsertMedia(iso));

    CaddyBindingRecord binding;
    binding.machine_id = "mach-mode-a";
    binding.media_id = "media-mode-a-iso";
    binding.target_drive = "D";
    binding.slot_order = 1;
    ASSERT_TRUE(db.AddCaddyBinding(binding));

    CatalogItemRecord item;
    item.id = "item-mode-a";
    item.machine_id = "mach-mode-a";
    item.item_type = "GAME";
    item.title = "Command & Conquer";
    item.guest_working_dir = "\\C&C";
    item.guest_executable = "C&C.EXE";
    item.launch_mechanism = LaunchMechanism::DOS_AUTOEXEC_INJECT;
    item.return_on_exit = true;
    ASSERT_TRUE(db.InsertCatalogItem(item));

    ASSERT_TRUE(mgr.RequestLaunchItem("item-mode-a"));
    std::string conf;
    ASSERT_TRUE(mgr.SynthesizeAndPrepareLaunch(conf));

    // Verify Floppy B (drive index 1) mounts kiosk_dispatch.img and CD-ROM D mounts game_cd.iso before BOOT -l c
    size_t pos_b = conf.find("IMGMOUNT 1 \"");
    size_t pos_d = conf.find("IMGMOUNT D \"C:\\kiosk\\game_cd.iso\" -t iso -fs iso -ide 2m");
    size_t pos_boot = conf.find("BOOT -l c");
    EXPECT_NE(std::string::npos, pos_b);
    EXPECT_NE(std::string::npos, conf.find(KioskHost::GetEmulatorPath(KioskHost::GetSessionDispatchImagePath()) + "\" -t floppy -fs none"));
    EXPECT_NE(std::string::npos, pos_d);
    EXPECT_NE(std::string::npos, pos_boot);
    EXPECT_LT(pos_b, pos_boot);
    EXPECT_LT(pos_d, pos_boot);

    mgr.Shutdown();
    KioskTestRemove(temp_hdd.c_str());
}

TEST(KioskBootInjectorTest, RealHddMachineOnlyBootMountsIdleDispatchVolumeWithoutKioskGoBat) {
    auto& db = KioskDatabase::GetInstance();
    auto& mgr = KioskManager::GetInstance();
    mgr.SetKioskModeActive(true);
    ASSERT_TRUE(mgr.Initialize(":memory:", ""));

    // Create a valid temporary FAT12 HDD image for Machine-Only boot
    std::vector<DispatchFileEntry> hdd_files;
    DispatchFileEntry guest_autoexec;
    guest_autoexec.filename_8_3 = "AUTOEXEC.BAT";
    const std::string guest_autoexec_text = "PROMPT $P$G\r\nPATH C:\\DOS\r\n";
    guest_autoexec.data.assign(guest_autoexec_text.begin(), guest_autoexec_text.end());
    hdd_files.push_back(guest_autoexec);
    std::vector<uint8_t> hdd_img;
    ASSERT_TRUE(BootInjector::GetInstance().BuildFat12ImageInMemory(hdd_files, hdd_img));
    const std::string temp_hdd = KioskHost::GetSessionDispatchImagePath() + ".mode_b_hdd.img";
    {
        KioskTestOfstream ofs(temp_hdd.c_str(), std::ios::binary | std::ios::trunc);
        ofs.write(reinterpret_cast<const char*>(hdd_img.data()), static_cast<std::streamsize>(hdd_img.size()));
    }

    MachineRecord m;
    m.id = "mach-mode-b";
    m.display_name = "Pure DOS 6.22 Workstation";
    m.archetype_id = KioskArchetypes::DX_386;
    m.archetype_tier = 3;
    m.boot_mode = BootMode::REAL_HDD_BOOT;
    m.primary_hdd_path = temp_hdd;
    m.primary_hdd_chs = "520,16,63";
    ASSERT_TRUE(db.InsertMachine(m));

    ASSERT_TRUE(mgr.RequestLaunchMachine("mach-mode-b"));
    std::string conf;
    ASSERT_TRUE(mgr.SynthesizeAndPrepareLaunch(conf));

    // Verify Floppy B mounts kiosk_dispatch.img
    EXPECT_NE(std::string::npos, conf.find("IMGMOUNT 1 \""));
    EXPECT_NE(std::string::npos, conf.find(KioskHost::GetEmulatorPath(KioskHost::GetSessionDispatchImagePath()) + "\" -t floppy -fs none"));

    const std::string dispatch_path = mgr.GetActiveDispatchImagePath();
    ASSERT_FALSE(dispatch_path.empty());

    std::vector<uint8_t> image_bytes;
    {
        KioskTestIfstream ifs(dispatch_path.c_str(), std::ios::binary);
        ASSERT_TRUE(ifs.is_open());
        image_bytes.assign((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    }

    // Idle dispatch volume contains KIOSKEXT.COM (for manual shutdown) but NO KIOSKGO.BAT
    std::vector<uint8_t> ext_bytes;
    EXPECT_TRUE(BootInjector::GetInstance().ReadFileFromFat12Image(image_bytes, "KIOSKEXT.COM", ext_bytes));
    EXPECT_EQ(KIOSKEXT_COM_SIZE, ext_bytes.size());

    std::vector<uint8_t> bat_bytes;
    EXPECT_FALSE(BootInjector::GetInstance().ReadFileFromFat12Image(image_bytes, "KIOSKGO.BAT", bat_bytes));

    // Part 24 (§9.2): a machine-only boot leaves the guest disk untouched; only a title
    // launch installs the AUTOEXEC dispatch hook.
    {
        std::vector<uint8_t> hdd_after;
        {
            KioskTestIfstream ifs(temp_hdd.c_str(), std::ios::binary);
            ASSERT_TRUE(ifs.is_open());
            hdd_after.assign((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        }
        std::vector<uint8_t> autoexec_after;
        ASSERT_TRUE(BootInjector::GetInstance().ReadFileFromFat12Image(hdd_after, "AUTOEXEC.BAT", autoexec_after));
        EXPECT_EQ(guest_autoexec_text, std::string(autoexec_after.begin(), autoexec_after.end()));
    }

    // Verify missing primary_hdd_path fails SynthesizeAndPrepareLaunch and recovers to STATE_SHELL_INTERACTIVE
    MachineRecord m_missing;
    m_missing.id = "mach-missing-hdd";
    m_missing.display_name = "Missing HDD Rig";
    m_missing.archetype_id = KioskArchetypes::DX_386;
    m_missing.archetype_tier = 3;
    m_missing.boot_mode = BootMode::REAL_HDD_BOOT;
    m_missing.primary_hdd_path = "C:\\kiosk\\nonexistent_hdd_image_12345.img";
    ASSERT_TRUE(db.InsertMachine(m_missing));

    mgr.OnGuestShutdown(KioskShutdownReason::SHELL_EXIT); // End the previous session first
    ASSERT_TRUE(mgr.RequestLaunchMachine("mach-missing-hdd"));
    std::string conf_failed;
    EXPECT_FALSE(mgr.SynthesizeAndPrepareLaunch(conf_failed));
    EXPECT_EQ(KioskState::STATE_SHELL_INTERACTIVE, mgr.GetState());

    mgr.Shutdown();
    KioskTestRemove(temp_hdd.c_str());
}

TEST(KioskBootInjectorTest, RealHddCarouselLaunchReservesDriveBForDispatchAndQueuesDriveBCaddyOnDriveA) {
    auto& db = KioskDatabase::GetInstance();
    auto& mgr = KioskManager::GetInstance();
    mgr.SetKioskModeActive(true);
    ASSERT_TRUE(mgr.Initialize(":memory:", ""));

    std::vector<DispatchFileEntry> hdd_files;
    std::vector<uint8_t> hdd_img;
    ASSERT_TRUE(BootInjector::GetInstance().BuildFat12ImageInMemory(hdd_files, hdd_img));
    const std::string temp_hdd = KioskHost::GetSessionDispatchImagePath() + ".conflict_hdd.img";
    {
        KioskTestOfstream ofs(temp_hdd.c_str(), std::ios::binary | std::ios::trunc);
        ofs.write(reinterpret_cast<const char*>(hdd_img.data()), static_cast<std::streamsize>(hdd_img.size()));
    }

    MachineRecord m;
    m.id = "mach-b-conflict";
    m.display_name = "486 Dual Floppy Rig";
    m.archetype_id = KioskArchetypes::DX2_486;
    m.archetype_tier = 4;
    m.boot_mode = BootMode::REAL_HDD_BOOT;
    m.primary_hdd_path = temp_hdd;
    m.primary_hdd_chs = "520,16,63";
    ASSERT_TRUE(db.InsertMachine(m));

    MediaPoolRecord flop_a;
    flop_a.id = "media-flop-a";
    flop_a.file_path = "C:\\kiosk\\disk1.img";
    flop_a.media_type = "FLOPPY_35_1440K";
    flop_a.physical_style = "BEIGE_35";
    flop_a.label_font_style = "PRINTED_OEM";
    flop_a.label_title = "Disk 1";
    ASSERT_TRUE(db.InsertMedia(flop_a));

    MediaPoolRecord flop_b;
    flop_b.id = "media-flop-b";
    flop_b.file_path = "C:\\kiosk\\disk2_on_b.img";
    flop_b.media_type = "FLOPPY_35_1440K";
    flop_b.physical_style = "BLUE_35";
    flop_b.label_font_style = "PRINTED_OEM";
    flop_b.label_title = "Disk 2";
    ASSERT_TRUE(db.InsertMedia(flop_b));

    CatalogItemRecord item;
    item.id = "item-b-conflict";
    item.machine_id = "mach-b-conflict";
    item.item_type = "GAME";
    item.title = "Ultima VII";
    item.guest_working_dir = "\\ULTIMA7";
    item.guest_executable = "ULTIMA7.COM";
    item.launch_mechanism = LaunchMechanism::DOS_AUTOEXEC_INJECT;
    item.return_on_exit = true;
    ASSERT_TRUE(db.InsertCatalogItem(item));

    CaddyBindingRecord bind_a;
    bind_a.catalog_item_id = "item-b-conflict";
    bind_a.media_id = "media-flop-a";
    bind_a.target_drive = "A";
    bind_a.slot_order = 1;
    ASSERT_TRUE(db.AddCaddyBinding(bind_a));

    CaddyBindingRecord bind_b;
    bind_b.catalog_item_id = "item-b-conflict";
    bind_b.media_id = "media-flop-b";
    bind_b.target_drive = "B";
    bind_b.slot_order = 1;
    ASSERT_TRUE(db.AddCaddyBinding(bind_b));

    // Mode A (Carousel Item Launch): B: must mount kiosk_dispatch.img, while B: caddy floppy is queued on A: (IMGMOUNT 0)
    ASSERT_TRUE(mgr.RequestLaunchItem("item-b-conflict"));
    std::string conf_item;
    ASSERT_TRUE(mgr.SynthesizeAndPrepareLaunch(conf_item));

    EXPECT_NE(std::string::npos, conf_item.find("IMGMOUNT 0 \"C:\\kiosk\\disk1.img\" \"C:\\kiosk\\disk2_on_b.img\" -t floppy -fs none"));
    EXPECT_NE(std::string::npos, conf_item.find("IMGMOUNT 1 \""));
    EXPECT_NE(std::string::npos, conf_item.find(KioskHost::GetEmulatorPath(KioskHost::GetSessionDispatchImagePath()) + "\" -t floppy -fs none"));
    EXPECT_EQ(std::string::npos, conf_item.find("IMGMOUNT 1 \"C:\\kiosk\\disk2_on_b.img\""));

    // Mode B (Machine-Only Boot): An explicit machine B: caddy binding is honored on IMGMOUNT 1
    CaddyBindingRecord mach_bind_b;
    mach_bind_b.machine_id = "mach-b-conflict";
    mach_bind_b.media_id = "media-flop-b";
    mach_bind_b.target_drive = "B";
    mach_bind_b.slot_order = 1;
    ASSERT_TRUE(db.AddCaddyBinding(mach_bind_b));

    mgr.OnGuestShutdown(KioskShutdownReason::SHELL_EXIT); // End the item session before booting the machine
    ASSERT_TRUE(mgr.RequestLaunchMachine("mach-b-conflict"));
    std::string conf_mach;
    ASSERT_TRUE(mgr.SynthesizeAndPrepareLaunch(conf_mach));

    EXPECT_NE(std::string::npos, conf_mach.find("IMGMOUNT 1 \"C:\\kiosk\\disk2_on_b.img\" -t floppy -fs none"));

    mgr.Shutdown();
    KioskTestRemove(temp_hdd.c_str());
}

TEST(KioskBootInjectorTest, HostAutoexecPreservesExistingCommandsAndRejectsCorruptImage) {
    // 1. Verify plain-text host AUTOEXEC.BAT preserves all existing lines and appends hook
    const std::string host_autoexec_path = KioskHost::GetSessionDispatchImagePath() + ".host_autoexec.bat";
    const std::string initial_commands = "@ECHO OFF\r\nSET BLASTER=A220 I7 D1 H5 T6\r\nLH C:\\DOS\\SMARTDRV.EXE\r\n";
    {
        KioskTestOfstream out(host_autoexec_path.c_str(), std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(out.is_open());
        out.write(initial_commands.data(), static_cast<std::streamsize>(initial_commands.size()));
    }

    EXPECT_TRUE(BootInjector::GetInstance().EnsureOneTimeAutoexecHook(host_autoexec_path));

    std::string result_content;
    {
        KioskTestIfstream in(host_autoexec_path.c_str(), std::ios::binary);
        ASSERT_TRUE(in.is_open());
        result_content.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }
    EXPECT_EQ(0U, result_content.find(initial_commands));
    EXPECT_NE(std::string::npos, result_content.find("IF EXIST B:\\KIOSKGO.BAT CALL B:\\KIOSKGO.BAT\r\n"));
    EXPECT_EQ(std::string::npos, result_content.find('\0'));
    KioskTestRemove(host_autoexec_path.c_str());

    // 2. Verify hook is inserted BEFORE a trailing WIN / C:\WINDOWS\WIN.COM startup line
    const std::string win_autoexec = "@ECHO OFF\r\nPATH C:\\WINDOWS;C:\\DOS\r\nC:\\WINDOWS\\WIN.COM\r\n";
    const std::string injected_win = BootInjector::InjectAutoexecHookToString(win_autoexec);
    size_t hook_pos = injected_win.find("IF EXIST B:\\KIOSKGO.BAT CALL B:\\KIOSKGO.BAT");
    size_t win_pos = injected_win.find("C:\\WINDOWS\\WIN.COM");
    ASSERT_NE(std::string::npos, hook_pos);
    ASSERT_NE(std::string::npos, win_pos);
    EXPECT_LT(hook_pos, win_pos);

    // 3. Verify a small (< 64 KB) or large (>= 64 KB) .img file without a 0x55AA signature is rejected untouched
    const std::string bad_img_path = KioskHost::GetSessionDispatchImagePath() + ".bad_raw.img";
    std::vector<char> raw_pattern(4096, 'X');
    {
        KioskTestOfstream out(bad_img_path.c_str(), std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(out.is_open());
        out.write(raw_pattern.data(), static_cast<std::streamsize>(raw_pattern.size()));
    }

    EXPECT_FALSE(BootInjector::GetInstance().EnsureOneTimeAutoexecHook(bad_img_path));

    std::vector<char> after_bytes;
    {
        KioskTestIfstream in(bad_img_path.c_str(), std::ios::binary);
        ASSERT_TRUE(in.is_open());
        after_bytes.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }
    EXPECT_EQ(raw_pattern, after_bytes);
    KioskTestRemove(bad_img_path.c_str());
}

TEST(KioskBootInjectorTest, MbrPartitionedFat16AndFat32AutoexecHookCreationAndClusterGrowth) {
    auto write_le16 = [](uint8_t* p, uint16_t val) {
        p[0] = static_cast<uint8_t>(val & 0xFFU);
        p[1] = static_cast<uint8_t>((val >> 8) & 0xFFU);
    };
    auto write_le32 = [](uint8_t* p, uint32_t val) {
        p[0] = static_cast<uint8_t>(val & 0xFFU);
        p[1] = static_cast<uint8_t>((val >> 8) & 0xFFU);
        p[2] = static_cast<uint8_t>((val >> 16) & 0xFFU);
        p[3] = static_cast<uint8_t>((val >> 24) & 0xFFU);
    };
    auto read_le16 = [](const uint8_t* p) -> uint16_t {
        return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
    };
    auto read_le32 = [](const uint8_t* p) -> uint32_t {
        return static_cast<uint32_t>(p[0]) |
               (static_cast<uint32_t>(p[1]) << 8) |
               (static_cast<uint32_t>(p[2]) << 16) |
               (static_cast<uint32_t>(p[3]) << 24);
    };

    // ------------------------------------------------------------------------
    // Part 1: MBR-Partitioned FAT16 Image with Cluster Boundary Growth
    // ------------------------------------------------------------------------
    // Layout:
    // - LBA 0: MBR with active partition (status 0x80, type 0x06) at LBA 63, count 4200
    // - Partition VBR at LBA 63:
    //   BytsPerSec=512, SecPerClus=1 (512B cluster), RsvdSecCnt=1, NumFATs=2,
    //   RootEntCnt=32 (2 sectors), FATSz16=17, TotSec16=4200 -> 4163 clusters (>= 4085 -> FAT16)
    // - Existing AUTOEXEC.BAT has 480 bytes in Cluster 2 (so adding the 97-byte hook forces a 2nd cluster allocation)
    const uint32_t fat16_lba_start = 63;
    const uint32_t fat16_part_sectors = 4200;
    const uint32_t fat16_total_sectors = fat16_lba_start + fat16_part_sectors;
    std::vector<uint8_t> fat16_img(static_cast<size_t>(fat16_total_sectors) * 512U, 0);

    // MBR at LBA 0
    uint8_t* mbr16 = fat16_img.data();
    mbr16[0x1BE + 0] = 0x80; // Active bootable
    mbr16[0x1BE + 4] = 0x06; // FAT16B
    write_le32(mbr16 + 0x1BE + 8, fat16_lba_start);
    write_le32(mbr16 + 0x1BE + 12, fat16_part_sectors);
    mbr16[510] = 0x55;
    mbr16[511] = 0xAA;

    // FAT16 VBR at LBA 63
    const size_t part16_off = static_cast<size_t>(fat16_lba_start) * 512U;
    uint8_t* vbr16 = fat16_img.data() + part16_off;
    vbr16[0] = 0xEB;
    vbr16[1] = 0x3C;
    vbr16[2] = 0x90;
    std::memcpy(vbr16 + 3, "MSDOS5.0", 8);
    write_le16(vbr16 + 11, 512);  // BytsPerSec
    vbr16[13] = 1;                // SecPerClus (512 bytes)
    write_le16(vbr16 + 14, 1);    // RsvdSecCnt
    vbr16[16] = 2;                // NumFATs
    write_le16(vbr16 + 17, 32);   // RootEntCnt (2 sectors)
    write_le16(vbr16 + 19, static_cast<uint16_t>(fat16_part_sectors)); // TotSec16
    vbr16[21] = 0xF8;             // Fixed disk media
    write_le16(vbr16 + 22, 17);   // FATSz16
    vbr16[510] = 0x55;
    vbr16[511] = 0xAA;

    const size_t fat16_1_off = part16_off + 1U * 512U;
    const size_t fat16_2_off = part16_off + (1U + 17U) * 512U;
    const size_t root16_off = part16_off + (1U + 34U) * 512U;
    const size_t data16_off = part16_off + (1U + 34U + 2U) * 512U; // first_data_sec = 37

    // Initialize FAT1 and FAT2 media headers and Cluster 2 EOF (0xFFFF)
    write_le16(fat16_img.data() + fat16_1_off + 0, 0xFFF8U);
    write_le16(fat16_img.data() + fat16_1_off + 2, 0xFFFFU);
    write_le16(fat16_img.data() + fat16_1_off + 4, 0xFFFFU); // Cluster 2 = EOF
    std::memcpy(fat16_img.data() + fat16_2_off, fat16_img.data() + fat16_1_off, 17U * 512U);

    // Seed a 480-byte AUTOEXEC.BAT in Cluster 2 (root entry 0)
    std::string seed_fat16_autoexec = "@ECHO OFF\r\n";
    while (seed_fat16_autoexec.size() < 470U) {
        seed_fat16_autoexec += "REM PADDING LINE FOR CLUSTER BOUNDARY EXPANSION\r\n";
    }
    seed_fat16_autoexec.resize(478U, 'X');
    seed_fat16_autoexec += "\r\n"; // 480 bytes total

    uint8_t* dent16 = fat16_img.data() + root16_off;
    std::memcpy(dent16, "AUTOEXECBAT", 11);
    dent16[11] = 0x20;
    write_le16(dent16 + 26, 2); // FirstCluster = 2
    write_le32(dent16 + 28, static_cast<uint32_t>(seed_fat16_autoexec.size()));
    std::memcpy(fat16_img.data() + data16_off, seed_fat16_autoexec.data(), seed_fat16_autoexec.size());

    const std::string temp_fat16_path = KioskHost::GetSessionDispatchImagePath() + ".mbr_fat16_test.img";
    {
        KioskTestOfstream out(temp_fat16_path.c_str(), std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(out.is_open());
        out.write(reinterpret_cast<const char*>(fat16_img.data()), static_cast<std::streamsize>(fat16_img.size()));
    }

    ASSERT_TRUE(BootInjector::GetInstance().EnsureOneTimeAutoexecHook(temp_fat16_path));

    // Read modified FAT16 image back and verify 2-cluster chain (Cluster 2 -> Cluster 3 -> 0xFFFF) in both FATs
    std::vector<uint8_t> mod_fat16;
    {
        KioskTestIfstream in(temp_fat16_path.c_str(), std::ios::binary);
        ASSERT_TRUE(in.is_open());
        mod_fat16.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }
    EXPECT_EQ(3U, read_le16(mod_fat16.data() + fat16_1_off + 2 * 2));
    EXPECT_EQ(0xFFFFU, read_le16(mod_fat16.data() + fat16_1_off + 3 * 2));
    EXPECT_EQ(3U, read_le16(mod_fat16.data() + fat16_2_off + 2 * 2));
    EXPECT_EQ(0xFFFFU, read_le16(mod_fat16.data() + fat16_2_off + 3 * 2));

    uint32_t new_fat16_size = read_le32(mod_fat16.data() + root16_off + 28);
    EXPECT_GT(new_fat16_size, 512U);
    ASSERT_LE(new_fat16_size, 1024U);

    // Reconstruct file data across Cluster 2 and Cluster 3
    std::string reconstructed16;
    reconstructed16.append(reinterpret_cast<const char*>(mod_fat16.data() + data16_off), 512U);
    reconstructed16.append(reinterpret_cast<const char*>(mod_fat16.data() + data16_off + 512U), new_fat16_size - 512U);
    EXPECT_EQ(0U, reconstructed16.find(seed_fat16_autoexec));
    EXPECT_NE(std::string::npos, reconstructed16.find("IF EXIST B:\\KIOSKGO.BAT CALL B:\\KIOSKGO.BAT\r\n"));

    // Verify idempotency on second call
    EXPECT_TRUE(BootInjector::GetInstance().EnsureOneTimeAutoexecHook(temp_fat16_path));
    KioskTestRemove(temp_fat16_path.c_str());

    // ------------------------------------------------------------------------
    // Part 2: MBR-Partitioned FAT32 Image with Missing AUTOEXEC.BAT Creation
    // ------------------------------------------------------------------------
    // Layout:
    // - LBA 0: MBR with active partition (status 0x80, type 0x0C) at LBA 63, count 200
    // - Partition VBR at LBA 63:
    //   BytsPerSec=512, SecPerClus=1, RsvdSecCnt=32, NumFATs=2, RootEntCnt=0,
    //   FATSz16=0, TotSec32=200, FATSz32=2, RootClus=2
    const uint32_t fat32_lba_start = 63;
    const uint32_t fat32_part_sectors = 200;
    const uint32_t fat32_total_sectors = fat32_lba_start + fat32_part_sectors;
    std::vector<uint8_t> fat32_img(static_cast<size_t>(fat32_total_sectors) * 512U, 0);

    uint8_t* mbr32 = fat32_img.data();
    mbr32[0x1BE + 0] = 0x80; // Active
    mbr32[0x1BE + 4] = 0x0C; // FAT32 LBA
    write_le32(mbr32 + 0x1BE + 8, fat32_lba_start);
    write_le32(mbr32 + 0x1BE + 12, fat32_part_sectors);
    mbr32[510] = 0x55;
    mbr32[511] = 0xAA;

    const size_t part32_off = static_cast<size_t>(fat32_lba_start) * 512U;
    uint8_t* vbr32 = fat32_img.data() + part32_off;
    vbr32[0] = 0xEB;
    vbr32[1] = 0x58;
    vbr32[2] = 0x90;
    std::memcpy(vbr32 + 3, "MSWIN4.1", 8);
    write_le16(vbr32 + 11, 512);  // BytsPerSec
    vbr32[13] = 1;                // SecPerClus
    write_le16(vbr32 + 14, 32);   // RsvdSecCnt
    vbr32[16] = 2;                // NumFATs
    write_le16(vbr32 + 17, 0);    // RootEntCnt (0 for FAT32)
    write_le16(vbr32 + 19, 0);    // TotSec16 (0 for FAT32)
    vbr32[21] = 0xF8;
    write_le16(vbr32 + 22, 0);    // FATSz16 (0 for FAT32)
    write_le32(vbr32 + 32, fat32_part_sectors); // TotSec32
    write_le32(vbr32 + 36, 2);    // FATSz32 (2 sectors per FAT)
    write_le32(vbr32 + 44, 2);    // RootClus = 2
    vbr32[510] = 0x55;
    vbr32[511] = 0xAA;

    const size_t fat32_1_off = part32_off + 32U * 512U;
    const size_t fat32_2_off = part32_off + 34U * 512U;
    const size_t data32_off = part32_off + 36U * 512U; // Cluster 2 = Root directory

    write_le32(fat32_img.data() + fat32_1_off + 0, 0x0FFFFFF8U);
    write_le32(fat32_img.data() + fat32_1_off + 4, 0x0FFFFFFFU);
    write_le32(fat32_img.data() + fat32_1_off + 8, 0x0FFFFFFFU); // Cluster 2 (Root dir) = EOF
    std::memcpy(fat32_img.data() + fat32_2_off, fat32_img.data() + fat32_1_off, 2U * 512U);

    const std::string temp_fat32_path = KioskHost::GetSessionDispatchImagePath() + ".mbr_fat32_test.img";
    {
        KioskTestOfstream out(temp_fat32_path.c_str(), std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(out.is_open());
        out.write(reinterpret_cast<const char*>(fat32_img.data()), static_cast<std::streamsize>(fat32_img.size()));
    }

    // First call creates AUTOEXEC.BAT in the FAT32 root directory cluster (Cluster 2) and allocates Cluster 3 for its content
    ASSERT_TRUE(BootInjector::GetInstance().EnsureOneTimeAutoexecHook(temp_fat32_path));

    std::vector<uint8_t> mod_fat32;
    {
        KioskTestIfstream in(temp_fat32_path.c_str(), std::ios::binary);
        ASSERT_TRUE(in.is_open());
        mod_fat32.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }

    const uint8_t* root32_ent = mod_fat32.data() + data32_off;
    EXPECT_EQ(0, std::memcmp(root32_ent, "AUTOEXECBAT", 11));
    uint32_t fst_clus32 = (static_cast<uint32_t>(read_le16(root32_ent + 20)) << 16) | read_le16(root32_ent + 26);
    uint32_t file_size32 = read_le32(root32_ent + 28);
    EXPECT_EQ(3U, fst_clus32);
    EXPECT_EQ(BootInjector::GetAutoexecHookBlock().size(), file_size32);

    std::string created_fat32_content(
        reinterpret_cast<const char*>(mod_fat32.data() + data32_off + (fst_clus32 - 2U) * 512U),
        file_size32
    );
    EXPECT_EQ(BootInjector::GetAutoexecHookBlock(), created_fat32_content);

    // Second call is idempotent
    EXPECT_TRUE(BootInjector::GetInstance().EnsureOneTimeAutoexecHook(temp_fat32_path));
    KioskTestRemove(temp_fat32_path.c_str());
}

TEST(KioskBootInjectorTest, WindowsLaunchMechanismsSynthesis) {
    MachineRecord m;
    m.id = "mach-win98";
    m.archetype_id = KioskArchetypes::PENTIUM_3DFX;
    m.archetype_tier = 5;
    m.os_id = "WIN98_SE";
    m.boot_mode = BootMode::REAL_HDD_BOOT;

    // 1. Explicit WIN9X_RUNONCE_HOOK with spaced working directory and spaced executable
    CatalogItemRecord win9x_game;
    win9x_game.guest_working_dir = "C:\\Program Files\\Valve/Half-Life";
    win9x_game.guest_executable = "HL.EXE";
    win9x_game.guest_arguments = "-console -game cstrike";
    win9x_game.launch_mechanism = LaunchMechanism::WIN9X_RUNONCE_HOOK;
    win9x_game.return_on_exit = true;

    std::string bat_win9x = BootInjector::GetInstance().SynthesizeKioskGoBat(m, win9x_game);
    EXPECT_NE(std::string::npos, bat_win9x.find("C:\r\n"));
    EXPECT_NE(std::string::npos, bat_win9x.find("CD \"\\Program Files\\Valve\\Half-Life\"\r\n"));
    EXPECT_NE(std::string::npos, bat_win9x.find("C:\\WINDOWS\\WIN.COM HL.EXE -console -game cstrike\r\n"));
    EXPECT_NE(std::string::npos, bat_win9x.find("B:\\KIOSKEXT.COM\r\n"));

    // 2. WIN3X_PROGMAN_HOOK also launches through WIN.COM; no return hook when return_on_exit is off
    CatalogItemRecord win3x_app;
    win3x_app.guest_working_dir = "C:\\GAMES\\DIABLO";
    win3x_app.guest_executable = "DiabloLauncher.exe";
    win3x_app.launch_mechanism = LaunchMechanism::WIN3X_PROGMAN_HOOK;
    win3x_app.return_on_exit = false;

    std::string bat_win3x = BootInjector::GetInstance().SynthesizeKioskGoBat(m, win3x_app);
    EXPECT_NE(std::string::npos, bat_win3x.find("C:\\WINDOWS\\WIN.COM DiabloLauncher.exe\r\n"));
    EXPECT_EQ(std::string::npos, bat_win3x.find("KIOSKEXT.COM"));

    // 3. A DOS item on a Windows machine runs directly: the item's mechanism decides, not os_id
    CatalogItemRecord dos_on_win = win3x_app;
    dos_on_win.launch_mechanism = LaunchMechanism::DOS_AUTOEXEC_INJECT;
    std::string bat_dos_on_win = BootInjector::GetInstance().SynthesizeKioskGoBat(m, dos_on_win);
    EXPECT_EQ(std::string::npos, bat_dos_on_win.find("WIN.COM"));
    EXPECT_NE(std::string::npos, bat_dos_on_win.find("DiabloLauncher.exe\r\n"));
}

// ----------------------------------------------------------------------------
// Phase 4: Skeuomorphic Media Caddy & Runtime Disk-Swap Overlay Tests
// ----------------------------------------------------------------------------

namespace {

void AdvanceEmulatedPicTimeMs(int milliseconds) {
    if (CPU_CycleMax <= 0) {
        CPU_CycleMax = 3000;
    }
    for (int ms = 0; ms < milliseconds; ++ms) {
        CPU_CycleLeft = CPU_CycleMax;
        CPU_Cycles = 0;
        TIMER_AddTick();
        CPU_CycleLeft = CPU_CycleMax;
        CPU_Cycles = 0;
        PIC_RunQueue();
    }
}

bool WriteRawFloppyFileWithVolumeLabel(
    const std::string& path,
    size_t total_bytes,
    const std::string& bpb_label,
    const std::string& root_vol_label = ""
) {
    std::vector<uint8_t> img(total_bytes, 0);
    if (total_bytes < 4096) return false;

    // Minimal valid FAT12 BPB
    img[0x00] = 0xEB; img[0x01] = 0x3C; img[0x02] = 0x90;
    std::memcpy(&img[0x03], "MSDOS5.0", 8);
    img[0x0B] = 0x00; img[0x0C] = 0x02; // 512 bytes/sec
    img[0x0D] = 0x01;                   // 1 sec/clus
    img[0x0E] = 0x01; img[0x0F] = 0x00; // 1 reserved sector
    img[0x10] = 0x02;                   // 2 FATs
    img[0x11] = 0xE0; img[0x12] = 0x00; // 224 root entries
    const uint16_t tot_sec = static_cast<uint16_t>(total_bytes / 512u);
    img[0x13] = static_cast<uint8_t>(tot_sec & 0xFFu);
    img[0x14] = static_cast<uint8_t>((tot_sec >> 8) & 0xFFu);
    img[0x15] = 0xF0;
    img[0x16] = 0x03; img[0x17] = 0x00; // 3 sectors/FAT
    img[0x18] = 18;   img[0x19] = 0;
    img[0x1A] = 2;    img[0x1B] = 0;
    img[0x26] = 0x29;                   // Extended boot signature
    std::memset(&img[0x2B], ' ', 11);
    for (size_t i = 0; i < bpb_label.size() && i < 11; ++i) {
        img[0x2B + i] = static_cast<uint8_t>(bpb_label[i]);
    }
    std::memcpy(&img[0x36], "FAT12   ", 8);
    img[0x1FE] = 0x55; img[0x1FF] = 0xAA;

    // Root directory starts at sector (1 + 2 * 3) = sector 7 (offset 7 * 512 = 3584)
    if (!root_vol_label.empty()) {
        const size_t root_ofs = 7u * 512u;
        std::memset(&img[root_ofs], ' ', 11);
        for (size_t i = 0; i < root_vol_label.size() && i < 11; ++i) {
            img[root_ofs + i] = static_cast<uint8_t>(root_vol_label[i]);
        }
        img[root_ofs + 11] = 0x08; // ATTR_VOLUME_ID
    }

    FILE* fp = KioskHost::OpenFile(path.c_str(), "wb");
    if (!fp) return false;
    const size_t written = std::fwrite(img.data(), 1, img.size(), fp);
    std::fclose(fp);
    return (written == img.size());
}

} // anonymous namespace

TEST(KioskDiskCaddyTest, MediaInspectorDetectsFloppyGeometriesAndFatVolumeLabel) {
    const std::string base = KioskHost::GetSessionDispatchImagePath();
    const std::string p360  = base + "_360k.img";
    const std::string p720  = base + "_720k.img";
    const std::string p1200 = base + "_1200k.img";
    const std::string p1440 = base + "_1440k.img";

    ASSERT_TRUE(WriteRawFloppyFileWithVolumeLabel(p360,  360u * 1024u,  "ULTIMA_IV", ""));
    ASSERT_TRUE(WriteRawFloppyFileWithVolumeLabel(p720,  720u * 1024u,  "NO NAME",   "MONKEY_DISK"));
    ASSERT_TRUE(WriteRawFloppyFileWithVolumeLabel(p1200, 1200u * 1024u, "WING_CMD1", ""));
    ASSERT_TRUE(WriteRawFloppyFileWithVolumeLabel(p1440, 1440u * 1024u, "DOOM2_DISK1", "MONKEY_DISK"));

    InspectedMediaInfo info360, info720, info1200, info1440;
    ASSERT_TRUE(MediaInspector::InspectMediaFile(KioskUsbBridge::GetInstance(), p360, info360));
    EXPECT_STREQ("FLOPPY_525_360K", info360.media_type.c_str());
    EXPECT_STREQ("CHARCOAL_525", info360.physical_style.c_str());
    EXPECT_STREQ("ULTIMA_IV", info360.volume_label.c_str());

    ASSERT_TRUE(MediaInspector::InspectMediaFile(KioskUsbBridge::GetInstance(), p720, info720));
    EXPECT_STREQ("FLOPPY_35_720K", info720.media_type.c_str());
    EXPECT_STREQ("MONKEY_DISK", info720.volume_label.c_str());

    ASSERT_TRUE(MediaInspector::InspectMediaFile(KioskUsbBridge::GetInstance(), p1200, info1200));
    EXPECT_STREQ("FLOPPY_525_1200K", info1200.media_type.c_str());
    EXPECT_STREQ("CHARCOAL_525", info1200.physical_style.c_str());
    EXPECT_STREQ("WING_CMD1", info1200.volume_label.c_str());

    ASSERT_TRUE(MediaInspector::InspectMediaFile(KioskUsbBridge::GetInstance(), p1440, info1440));
    EXPECT_STREQ("FLOPPY_35_1440K", info1440.media_type.c_str());
    EXPECT_STREQ("MONKEY_DISK", info1440.volume_label.c_str());

    KioskTestRemove(p360.c_str());
    KioskTestRemove(p720.c_str());
    KioskTestRemove(p1200.c_str());
    KioskTestRemove(p1440.c_str());
}

// Part 24 (§9.2): a Windows 95 OSR2 CD boots through an emulated 1.44 MB floppy (El Torito media
// type 2). BOOT -el-torito only boots no-emulation images ("Unable to locate bootable section"),
// so the kiosk reads the boot catalog to pick IMGMOUNT A -bootcd D + BOOT -l a for those discs.
TEST(KioskDiskCaddyTest, MediaInspectorReadsElToritoBootMediaType) {
    const std::string base = KioskHost::GetSessionDispatchImagePath();
    auto write_iso = [](const std::string& path, int media_type, bool bootable) {
        std::vector<uint8_t> iso(21u * 2048u, 0);
        uint8_t* pvd = &iso[16u * 2048u];
        pvd[0] = 0x01; std::memcpy(pvd + 1, "CD001", 5); pvd[6] = 0x01;
        uint8_t* next = &iso[17u * 2048u];
        if (bootable) {
            next[0] = 0x00; std::memcpy(next + 1, "CD001", 5); next[6] = 0x01;
            std::memcpy(next + 7, "EL TORITO SPECIFICATION", 23);
            next[0x47] = 19; // Boot catalog LBA (little-endian 32)
            uint8_t* cat = &iso[19u * 2048u];
            cat[0] = 0x01; cat[1] = 0x00; // Validation entry, x86
            cat[0x1E] = 0x55; cat[0x1F] = 0xAA;
            uint16_t sum = 0;
            for (int i = 0; i < 32; i += 2) sum = static_cast<uint16_t>(sum + (cat[i] | (cat[i + 1] << 8)));
            const uint16_t fix = static_cast<uint16_t>(0x10000 - sum);
            cat[0x1C] = static_cast<uint8_t>(fix & 0xFF); cat[0x1D] = static_cast<uint8_t>(fix >> 8);
            cat[32] = 0x88; cat[33] = static_cast<uint8_t>(media_type); cat[38] = 1; cat[40] = 20;
            next = &iso[18u * 2048u];
        }
        next[0] = 0xFF; std::memcpy(next + 1, "CD001", 5); // Terminator
        FILE* fp = KioskHost::OpenFile(path.c_str(), "wb");
        if (fp == nullptr) return false;
        const bool ok = std::fwrite(iso.data(), 1, iso.size(), fp) == iso.size();
        std::fclose(fp);
        return ok;
    };
    const std::string floppy_emu = base + "_eltorito_fd.iso";
    const std::string no_emu = base + "_eltorito_noemu.iso";
    const std::string plain = base + "_eltorito_none.iso";
    ASSERT_TRUE(write_iso(floppy_emu, 2, true));
    ASSERT_TRUE(write_iso(no_emu, 0, true));
    ASSERT_TRUE(write_iso(plain, 0, false));

    int media_type = -1;
    ASSERT_TRUE(MediaInspector::ReadElToritoBootMediaType(floppy_emu, media_type));
    EXPECT_EQ(2, media_type);
    ASSERT_TRUE(MediaInspector::ReadElToritoBootMediaType(no_emu, media_type));
    EXPECT_EQ(0, media_type);
    EXPECT_FALSE(MediaInspector::ReadElToritoBootMediaType(plain, media_type));
    EXPECT_FALSE(MediaInspector::ReadElToritoBootMediaType(base + "_missing.iso", media_type));

    // The synthesizer boots a floppy-emulation installer CD through drive A:
    MachineRecord m;
    m.id = "mach-cd-install";
    m.archetype_id = KioskArchetypes::PENTIUM_3DFX;
    m.archetype_tier = 5;
    m.boot_mode = BootMode::REAL_HDD_BOOT;
    m.primary_hdd_path = "C:\\kiosk\\hdd.img";
    CaddyBindingRecord cd;
    cd.target_drive = "D";
    cd.slot_order = 1;
    cd.resolved_file_path = "C:\\Media\\win95.iso";
    AutoexecInputs in;
    in.usb_containment_checked = true;
    in.boot_installer_media = true;
    in.cd_boot_floppy_emulation = true;
    const std::string fd = ConfigSynthesizer::GetInstance().SynthesizeAutoexec(m, nullptr, {cd}, in);
    EXPECT_NE(std::string::npos, fd.find("IMGMOUNT A -bootcd D\n"));
    EXPECT_NE(std::string::npos, fd.find("BOOT -l a\n"));
    EXPECT_EQ(std::string::npos, fd.find("BOOT -el-torito"));
    in.cd_boot_floppy_emulation = false;
    const std::string ne = ConfigSynthesizer::GetInstance().SynthesizeAutoexec(m, nullptr, {cd}, in);
    EXPECT_NE(std::string::npos, ne.find("BOOT -el-torito D:\n"));
    EXPECT_EQ(std::string::npos, ne.find("-bootcd"));

    // KioskManager reads the El Torito type of the CD the synthesizer will mount: the lowest
    // D: slot whose path it accepts. A path it drops ('%') must not decide the boot method.
    CaddyBindingRecord fd_cd;
    fd_cd.target_drive = "D";
    fd_cd.slot_order = 1;
    fd_cd.resolved_file_path = floppy_emu;
    EXPECT_TRUE(KioskManager::GetInstance().BuildAutoexecInputs({fd_cd}).cd_boot_floppy_emulation);
    const std::string unsafe_fd = base + "_eltorito%fd.iso";
    ASSERT_TRUE(write_iso(unsafe_fd, 2, true));
    CaddyBindingRecord unsafe_cd = fd_cd;
    unsafe_cd.resolved_file_path = unsafe_fd;
    CaddyBindingRecord noemu_cd = fd_cd;
    noemu_cd.slot_order = 2;
    noemu_cd.resolved_file_path = no_emu;
    EXPECT_FALSE(KioskManager::GetInstance().BuildAutoexecInputs({unsafe_cd, noemu_cd}).cd_boot_floppy_emulation);

    KioskTestRemove(floppy_emu.c_str());
    KioskTestRemove(no_emu.c_str());
    KioskTestRemove(plain.c_str());
    KioskTestRemove(unsafe_fd.c_str());
}

TEST(KioskDiskCaddyTest, MediaInspectorExtractsIso9660PvdAndCueRedbookAudio) {
    const std::string base = KioskHost::GetSessionDispatchImagePath();
    const std::string iso_path = base + "_sc2000.iso";
    const std::string cue_path = base + "_sc2000.cue";

    // Build a minimal 18-sector ISO9660 image with Primary Volume Descriptor at sector 16 (0x8000)
    std::vector<uint8_t> iso_bytes(18u * 2048u, 0);
    iso_bytes[0x8000] = 0x01; // Primary Volume Descriptor type
    std::memcpy(&iso_bytes[0x8001], "CD001", 5);
    iso_bytes[0x8006] = 0x01; // PVD version
    std::memset(&iso_bytes[0x8028], ' ', 32);
    const char* vol_id = "SC2000_SE_CD";
    std::memcpy(&iso_bytes[0x8028], vol_id, std::strlen(vol_id));

    // Terminator Volume Descriptor at sector 17
    iso_bytes[17u * 2048u] = 0xFF;
    std::memcpy(&iso_bytes[17u * 2048u + 1], "CD001", 5);

    {
        FILE* fp = KioskHost::OpenFile(iso_path.c_str(), "wb");
        ASSERT_NE(nullptr, fp);
        ASSERT_EQ(iso_bytes.size(), std::fwrite(iso_bytes.data(), 1, iso_bytes.size(), fp));
        std::fclose(fp);
    }

    {
        KioskTestOfstream cue_ofs(cue_path.c_str(), std::ios::binary);
        ASSERT_TRUE(cue_ofs.is_open());
        cue_ofs << "FILE \"" << iso_path << "\" BINARY\r\n"
                << "  TRACK 01 MODE1/2048\r\n"
                << "    INDEX 01 00:00:00\r\n"
                << "  TRACK 02 AUDIO\r\n"
                << "    INDEX 01 02:00:00\r\n";
    }

    InspectedMediaInfo iso_info;
    ASSERT_TRUE(MediaInspector::InspectMediaFile(KioskUsbBridge::GetInstance(), iso_path, iso_info));
    EXPECT_STREQ("CDROM_ISO", iso_info.media_type.c_str());
    EXPECT_STREQ("JEWEL_CD", iso_info.physical_style.c_str());
    EXPECT_STREQ("SC2000_SE_CD", iso_info.volume_label.c_str());
    EXPECT_FALSE(iso_info.has_redbook_audio);

    InspectedMediaInfo cue_info;
    ASSERT_TRUE(MediaInspector::InspectMediaFile(KioskUsbBridge::GetInstance(), cue_path, cue_info));
    EXPECT_STREQ("CDROM_CUE", cue_info.media_type.c_str());
    EXPECT_STREQ("JEWEL_CD", cue_info.physical_style.c_str());
    EXPECT_STREQ("SC2000_SE_CD", cue_info.volume_label.c_str());
    EXPECT_TRUE(cue_info.has_redbook_audio);

    KioskTestRemove(cue_path.c_str());
    KioskTestRemove(iso_path.c_str());
}

TEST(KioskDiskCaddyTest, DeterministicPhysicalStyleVarietyAndAngleJitter) {
    bool saw_beige = false;
    bool saw_blue = false;
    bool saw_black = false;

    for (int i = 0; i < 32; ++i) {
        const std::string seed = "floppy_seed_" + std::to_string(i);
        const std::string style1 = MediaInspector::ResolvePhysicalStyle("FLOPPY_35_1440K", "", seed);
        const std::string style2 = MediaInspector::ResolvePhysicalStyle("FLOPPY_35_1440K", "", seed);
        EXPECT_EQ(style1, style2); // Deterministic across runs

        const uint32_t crc_mod = MediaInspector::ComputeStringCrc32(seed) % 3u;
        if (crc_mod == 0u) {
            EXPECT_STREQ("BEIGE_35", style1.c_str());
            saw_beige = true;
        } else if (crc_mod == 1u) {
            EXPECT_STREQ("BLUE_35", style1.c_str());
            saw_blue = true;
        } else {
            EXPECT_STREQ("BLACK_35", style1.c_str());
            saw_black = true;
        }

        const float jitter1 = DiskCaddyView::ComputeStickerAngleJitterDeg(seed);
        const float jitter2 = DiskCaddyView::ComputeStickerAngleJitterDeg(seed);
        EXPECT_FLOAT_EQ(jitter1, jitter2);
        EXPECT_GE(jitter1, -0.8f);
        EXPECT_LE(jitter1, 0.8f);
    }

    EXPECT_TRUE(saw_beige);
    EXPECT_TRUE(saw_blue);
    EXPECT_TRUE(saw_black);

    // 5.25" always resolves to CHARCOAL_525; CD-ROM respects GOLD_CD
    EXPECT_STREQ("CHARCOAL_525",
                 MediaInspector::ResolvePhysicalStyle("FLOPPY_525_360K", "", "any").c_str());
    EXPECT_STREQ("GOLD_CD",
                 MediaInspector::ResolvePhysicalStyle("CDROM_ISO", "GOLD_CD", "any").c_str());
}

TEST(KioskRuntimeSwapTest, FloppyHotSwapTogglesFdc0x3F7DskChgAndHoldsDoorOpen100ms) {
    KioskTestModeGuard kiosk_mode(true); // The kiosk FDC behaviour runs only in kiosk mode
    const std::string base = KioskHost::GetSessionDispatchImagePath();
    const std::string disk1_path = base + "_swap_disk1.img";
    const std::string disk2_path = base + "_swap_disk2.img";
    const std::string diskb_path = base + "_swap_diskb.img";

    ASSERT_TRUE(WriteRawFloppyFileWithVolumeLabel(disk1_path, 1440u * 1024u, "DISK_ONE"));
    ASSERT_TRUE(WriteRawFloppyFileWithVolumeLabel(disk2_path, 1440u * 1024u, "DISK_TWO"));
    ASSERT_TRUE(WriteRawFloppyFileWithVolumeLabel(diskb_path, 1440u * 1024u, "DISK_BEE"));

    // Mount initial floppies in Drive A: (0) and Drive B: (1)
    ASSERT_TRUE(KioskMediaBridge::AppendAndSwapDisk(0, KioskHost::GetEmulatorPath(disk1_path), false, false));
    ASSERT_TRUE(KioskMediaBridge::AppendAndSwapDisk(1, KioskHost::GetEmulatorPath(diskb_path), false, false));

    // Close door after initial mount by advancing 110ms
    AdvanceEmulatedPicTimeMs(110);
    EXPECT_FALSE(FDC_IsDoorOpen(0));
    EXPECT_FALSE(FDC_IsDoorOpen(1));

    // Simulate guest clearing initial DSKCHG on A: and B:
    imageDiskChange[0] = false;
    imageDiskChange[1] = false;
    EXPECT_EQ(0u, FDC_DebugReadDIR(0) & 0x80u);
    EXPECT_EQ(0u, FDC_DebugReadDIR(1) & 0x80u);

    // Hot-swap Disk 2 into Drive A: with write_protected = true
    ASSERT_TRUE(KioskMediaBridge::AppendAndSwapDisk(0, KioskHost::GetEmulatorPath(disk2_path), false, true));
    ASSERT_NE(nullptr, imageDiskList[0]);
    EXPECT_EQ(KioskHost::GetEmulatorPath(disk2_path), KioskMediaBridge::GetActiveDiskPath(0));

    // Verify 100ms virtual door-open state & 0x3F7 bit 7 (0x80 DSKCHG) high on Drive A:,
    // while Drive B: remains untouched!
    EXPECT_TRUE(FDC_IsDoorOpen(0));
    EXPECT_NE(0u, FDC_DebugReadDIR(0) & 0x80u);
    EXPECT_FALSE(FDC_IsDoorOpen(1));
    EXPECT_EQ(0u, FDC_DebugReadDIR(1) & 0x80u);

    // Verify write-protection blocks sector writes with Int13Status::WriteProtected (0x03)
    uint8_t dummy_sector[512] = { 0 };
    EXPECT_EQ(Int13Status::WriteProtected, imageDiskList[0]->Write_AbsoluteSector(0, dummy_sector));

    // At 50ms of emulated CPU time, the virtual floppy door must STILL be held open
    AdvanceEmulatedPicTimeMs(50);
    EXPECT_TRUE(FDC_IsDoorOpen(0));
    EXPECT_NE(0u, FDC_DebugReadDIR(0) & 0x80u);

    // Past 100ms (e.g. +60ms -> 110ms total), the virtual door closes and DSKCHG remains latched
    AdvanceEmulatedPicTimeMs(60);
    EXPECT_FALSE(FDC_IsDoorOpen(0));
    EXPECT_TRUE(imageDiskChange[0]);
    EXPECT_NE(0u, FDC_DebugReadDIR(0) & 0x80u);

    // Clean up test floppy mounts
    KioskMediaBridge::EjectDriveMedia(0, false);
    KioskMediaBridge::EjectDriveMedia(1, false);
    KioskMediaBridge::DiscardEjectedMedia();
    for (int i = 0; i < MAX_SWAPPABLE_DISKS; ++i) {
        if (diskSwap[i] != NULL) {
            diskSwap[i]->Release();
            diskSwap[i] = NULL;
        }
    }
    KioskTestRemove(disk1_path.c_str());
    KioskTestRemove(disk2_path.c_str());
    KioskTestRemove(diskb_path.c_str());
}

TEST(KioskRuntimeSwapTest, AtapiCdRomHotSwapTriggersUnitAttentionAsc28) {
    KioskTestModeGuard kiosk_mode(true); // The kiosk ATAPI behaviour runs only in kiosk mode
    // 1. Immediate transition (0.0ms) -> LOAD_DISC_READIED with SK=0x06 (UNIT ATTENTION), ASC=0x28, ASCQ=0x00
    ASSERT_TRUE(KioskMediaBridge::NotifyATAPIMediaChange(3 /* Drive D: */, 0.0));
    uint8_t sk = 0, asc = 0, ascq = 0;
    int loading_mode = -1;
    ASSERT_TRUE(KioskMediaBridge::GetATAPISense(3, sk, asc, ascq, loading_mode));
    EXPECT_EQ(0x06u, sk);
    EXPECT_EQ(0x28u, asc);
    EXPECT_EQ(0x00u, ascq);

    // 2. Timed 250ms virtual tray eject/insert cycle:
    //    t=0ms:    LOAD_INSERT_CD (SK=0x02 NOT READY, ASC=0x3A MEDIUM NOT PRESENT)
    //    t=130ms:  LOAD_DISC_LOADING (SK=0x02 NOT READY, ASC=0x04, ASCQ=0x01 BECOMING READY)
    //    t=260ms:  LOAD_DISC_READIED (SK=0x06 UNIT ATTENTION, ASC=0x28, ASCQ=0x00 MEDIUM MAY HAVE CHANGED)
    ASSERT_TRUE(KioskMediaBridge::NotifyATAPIMediaChange(3 /* Drive D: */, 250.0));
    ASSERT_TRUE(KioskMediaBridge::GetATAPISense(3, sk, asc, ascq, loading_mode));
    EXPECT_EQ(0x02u, sk);
    EXPECT_EQ(0x3Au, asc);

    AdvanceEmulatedPicTimeMs(135);
    ASSERT_TRUE(KioskMediaBridge::GetATAPISense(3, sk, asc, ascq, loading_mode));
    EXPECT_EQ(0x02u, sk);
    EXPECT_EQ(0x04u, asc);
    EXPECT_EQ(0x01u, ascq);

    AdvanceEmulatedPicTimeMs(135);
    ASSERT_TRUE(KioskMediaBridge::GetATAPISense(3, sk, asc, ascq, loading_mode));
    EXPECT_EQ(0x06u, sk);
    EXPECT_EQ(0x28u, asc);
    EXPECT_EQ(0x00u, ascq);
}

// Part 24 (§9.1): in a 720x400 window the shelf kept a fixed 215 px and the Global Media drawer
// got no height at all, so Setup's disks 2 and 3 could not be picked from the pool.
TEST(KioskRuntimeOverlayLayoutTest, PoolDrawerKeepsRoomInASmallWindow) {
    EXPECT_FLOAT_EQ(215.0f, RuntimeOverlay::ShelfHeightWithPoolDrawer(800.0f)); // Large: unchanged
    const float avail = 230.0f; // What is left under the drive cards at 720x400
    const float shelf = RuntimeOverlay::ShelfHeightWithPoolDrawer(avail);
    EXPECT_GE(shelf, 60.0f);
    EXPECT_GE(avail - RuntimeOverlay::kFooterReserve - shelf, 60.0f);
    EXPECT_GT(RuntimeOverlay::ShelfHeightWithPoolDrawer(0.0f), 0.0f); // Never zero or negative
}

// PR #32 review: with an E: caddy binding a 720x400 overlay has four drive cards. Wrapped into
// two rows they left the drawer about 4 px. While the drawer is open the cards stay in one row
// (that row scrolls sideways); closed, they still wrap.
TEST(KioskRuntimeOverlayLayoutTest, DriveCardsStayInOneRowWhileThePoolDrawerIsOpen) {
    const float narrow = 700.0f; // Content width of a 720x400 overlay
    EXPECT_LT(RuntimeOverlay::DriveCardColumns(4, narrow, false), 4u); // Closed: wraps as before
    EXPECT_EQ(4u, RuntimeOverlay::DriveCardColumns(4, narrow, true));
    EXPECT_EQ(3u, RuntimeOverlay::DriveCardColumns(3, 2000.0f, false)); // Room for all: one row
    EXPECT_EQ(1u, RuntimeOverlay::DriveCardColumns(1, 100.0f, false));
    EXPECT_EQ(1u, RuntimeOverlay::DriveCardColumns(0, 100.0f, true)); // Never zero columns
}

// PR #32 review: in the shorter shelf (77 px at 720x400) a 188 px card showed only its top, and
// a CD card's label (about 105 px down) was cut off; keyboard and gamepad selection did not
// scroll. The selected card is scrolled so its middle is in view; a card that fits is shown whole.
TEST(KioskRuntimeOverlayLayoutTest, SelectedCaddyCardScrollsItsLabelIntoView) {
    const float card_h = 188.0f;
    const float view_h = 77.0f;
    const float label_y = 105.0f; // A CD card's label line, from the card's top
    for (float top : {0.0f, 202.0f}) { // First row and second row
        const float scroll = RuntimeOverlay::ScrollToShowCard(top, card_h, view_h, 0.0f);
        EXPECT_GE(top + label_y, scroll);
        EXPECT_LE(top + label_y + 14.0f, scroll + view_h);
    }
    // A card that fits the view: nothing moves when it is already fully shown...
    EXPECT_FLOAT_EQ(0.0f, RuntimeOverlay::ScrollToShowCard(10.0f, card_h, 215.0f, 0.0f));
    // ...and a card below the view is brought up just far enough to show it whole
    EXPECT_FLOAT_EQ(202.0f + card_h - 215.0f, RuntimeOverlay::ScrollToShowCard(202.0f, card_h, 215.0f, 0.0f));
    EXPECT_FLOAT_EQ(0.0f, RuntimeOverlay::ScrollToShowCard(0.0f, card_h, 215.0f, 150.0f)); // Above: up
}

// PR #32 review (second round): narrowing the window from five cards a row to three moved the
// selected card to the next row with the selection, shelf height and caddy size unchanged, so
// the shelf did not scroll to it. The shelf re-scrolls when the selected card's position in the
// shelf changes. The overlay rounds that position to whole pixels, so a manual scroll, which
// moves no card in shelf coordinates, leaves the key unchanged (this test checks the compare).
TEST(KioskRuntimeOverlayLayoutTest, SelectedCardThatMovesToAnotherRowScrollsIntoView) {
    RuntimeOverlay::CaddyScrollKey last;
    last.index = 4;
    last.shelf_height = 77.0f;
    last.card_top = 0.0f; // First row, five cards a row
    RuntimeOverlay::CaddyScrollKey now = last;
    EXPECT_FALSE(RuntimeOverlay::CaddyScrollKeyChanged(last, now)); // Same layout: no scroll
    now.card_top = 202.0f;                                         // Three a row: card 4 is on row two
    EXPECT_TRUE(RuntimeOverlay::CaddyScrollKeyChanged(last, now));
    now = last;
    now.index = 3;
    EXPECT_TRUE(RuntimeOverlay::CaddyScrollKeyChanged(last, now));
    now = last;
    now.shelf_height = 215.0f;
    EXPECT_TRUE(RuntimeOverlay::CaddyScrollKeyChanged(last, now));
    EXPECT_TRUE(RuntimeOverlay::CaddyScrollKeyChanged(RuntimeOverlay::CaddyScrollKey(), last)); // First frame
}

TEST_F(KioskDatabaseFixture, OverlayCachesSessionCaddyAndTogglesViewMode) {
    KioskTestModeGuard kiosk_mode(true); // Kiosk write protect exists only in kiosk mode
    const std::string base = KioskHost::GetSessionDispatchImagePath();
    const std::string disk1_path = base + "_ovl_disk1.img";
    const std::string disk2_path = base + "_ovl_disk2.img";
    ASSERT_TRUE(WriteRawFloppyFileWithVolumeLabel(disk1_path, 1440u * 1024u, "KQ6_DISK1"));
    ASSERT_TRUE(WriteRawFloppyFileWithVolumeLabel(disk2_path, 1440u * 1024u, "KQ6_DISK2"));

    KioskDatabase& db = KioskDatabase::GetInstance();

    MachineRecord mach;
    mach.id = "mach-486";
    mach.display_name = "486DX2 Sound Blaster 16";
    mach.archetype_id = KioskArchetypes::DX2_486;
    mach.archetype_tier = 4;
    mach.boot_mode = BootMode::INTEGRATED_DOS;
    ASSERT_TRUE(db.InsertMachine(mach));

    CatalogItemRecord item;
    item.id = "item-kq6";
    item.machine_id = mach.id;
    item.item_type = "GAME";
    item.title = "King's Quest VI";
    item.launch_mechanism = LaunchMechanism::INTEGRATED_AUTOEXEC;
    item.guest_executable = "SIERRA.EXE";
    ASSERT_TRUE(db.InsertCatalogItem(item));

    MediaPoolRecord m1;
    m1.id = "med-kq6-1";
    m1.file_path = disk1_path;
    m1.media_type = "FLOPPY_35_1440K";
    m1.label_title = "King's Quest VI - Disk 1";
    ASSERT_TRUE(db.InsertMedia(m1));

    MediaPoolRecord m2;
    m2.id = "med-kq6-2";
    m2.file_path = disk2_path;
    m2.media_type = "FLOPPY_35_1440K";
    m2.label_title = "King's Quest VI - Disk 2";
    m2.is_write_protected = true;
    ASSERT_TRUE(db.InsertMedia(m2));

    CaddyBindingRecord b1;
    b1.catalog_item_id = item.id;
    b1.media_id = m1.id;
    b1.target_drive = "A";
    b1.slot_order = 1;
    ASSERT_TRUE(db.AddCaddyBinding(b1));

    CaddyBindingRecord b2;
    b2.catalog_item_id = item.id;
    b2.media_id = m2.id;
    b2.target_drive = "A";
    b2.slot_order = 2;
    ASSERT_TRUE(db.AddCaddyBinding(b2));

    // Launch the item through the real lifecycle, then enter STATE_RUNTIME_OVERLAY
    KioskManager& km = KioskManager::GetInstance();
    ASSERT_TRUE(km.Initialize("", "")); // Keeps the fixture database open
    ASSERT_TRUE(km.RequestLaunchItem(item.id));
    std::string session_conf;
    ASSERT_TRUE(km.SynthesizeAndPrepareLaunch(session_conf));
    ASSERT_EQ(KioskState::STATE_EMULATION_RUNNING, km.GetState());
    km.EnterRuntimeOverlay();
    EXPECT_EQ(KioskState::STATE_RUNTIME_OVERLAY, km.GetState());

    RuntimeOverlay& ovl = RuntimeOverlay::GetInstance();
    ASSERT_GE(ovl.GetSessionCaddy().size(), 2u);
    EXPECT_STREQ("KQ6_DISK1", ovl.GetSessionCaddy()[0].media.volume_label.c_str());
    EXPECT_STREQ("KQ6_DISK2", ovl.GetSessionCaddy()[1].media.volume_label.c_str());
    EXPECT_EQ(CaddyViewMode::SKEUOMORPHIC, ovl.GetViewMode());

    // Toggle view mode via 'V' key event
    SDL_Event key_v = {};
    key_v.type = SDL_KEYDOWN;
    key_v.key.repeat = 0;
    key_v.key.keysym.sym = SDLK_v;
    EXPECT_TRUE(ovl.HandleInputEvent(key_v));
    EXPECT_EQ(CaddyViewMode::LIST, ovl.GetViewMode());

    // Toggle view mode back via Gamepad Y button event
    SDL_Event pad_y = {};
    pad_y.type = SDL_CONTROLLERBUTTONDOWN;
    pad_y.cbutton.button = SDL_CONTROLLER_BUTTON_Y;
    EXPECT_TRUE(ovl.HandleInputEvent(pad_y));
    EXPECT_EQ(CaddyViewMode::SKEUOMORPHIC, ovl.GetViewMode());

    // Perform hot-swap of Caddy Slot 1 (Disk 2, write-protected)
    ASSERT_TRUE(ovl.PerformHotSwapCaddySlot(1));
    EXPECT_EQ(KioskHost::GetEmulatorPath(disk2_path), KioskMediaBridge::GetActiveDiskPath(0));
    EXPECT_TRUE(FDC_IsWriteProtected(0));

    // Resume emulation
    km.ResumeEmulation();
    EXPECT_EQ(KioskState::STATE_EMULATION_RUNNING, km.GetState());

    KioskMediaBridge::EjectDriveMedia(0, false);
    KioskMediaBridge::DiscardEjectedMedia();
    for (int i = 0; i < MAX_SWAPPABLE_DISKS; ++i) {
        if (diskSwap[i] != NULL) {
            diskSwap[i]->Release();
            diskSwap[i] = NULL;
        }
    }
    KioskTestRemove(disk1_path.c_str());
    KioskTestRemove(disk2_path.c_str());
}

TEST(KioskRuntimeSwapTest, OverlayHotkeyChordLatchesUntilKeyRelease) {
    KioskManager& km = KioskManager::GetInstance();
    uint8_t kb_state[SDL_NUM_SCANCODES] = {};

    // Ensure clean unlatched state
    SDL_Event reset_evt = {};
    reset_evt.type = SDL_KEYUP;
    reset_evt.key.keysym.sym = SDLK_d;
    EXPECT_FALSE(km.IsOverlayHotkeyEvent(reset_evt, kb_state));

    // Simulate both F12 and D held in the same SDL event pump
    kb_state[SDL_SCANCODE_F12] = 1;
    kb_state[SDL_SCANCODE_D] = 1;

    SDL_Event f12_down = {};
    f12_down.type = SDL_KEYDOWN;
    f12_down.key.repeat = 0;
    f12_down.key.keysym.sym = SDLK_F12;
    f12_down.key.keysym.scancode = SDL_SCANCODE_F12;

    SDL_Event d_down = {};
    d_down.type = SDL_KEYDOWN;
    d_down.key.repeat = 0;
    d_down.key.keysym.sym = SDLK_d;
    d_down.key.keysym.scancode = SDL_SCANCODE_D;

    // First queued keydown triggers once; second queued keydown is suppressed by latch
    EXPECT_TRUE(km.IsOverlayHotkeyEvent(f12_down, kb_state));
    EXPECT_FALSE(km.IsOverlayHotkeyEvent(d_down, kb_state));

    // Releasing D clears the latch
    kb_state[SDL_SCANCODE_D] = 0;
    SDL_Event d_up = {};
    d_up.type = SDL_KEYUP;
    d_up.key.keysym.sym = SDLK_d;
    d_up.key.keysym.scancode = SDL_SCANCODE_D;
    EXPECT_FALSE(km.IsOverlayHotkeyEvent(d_up, kb_state));

    // Pressing D again while F12 is held triggers once more
    kb_state[SDL_SCANCODE_D] = 1;
    EXPECT_TRUE(km.IsOverlayHotkeyEvent(d_down, kb_state));

    // Clean up latch for subsequent tests
    kb_state[SDL_SCANCODE_F12] = 0;
    kb_state[SDL_SCANCODE_D] = 0;
    EXPECT_FALSE(km.IsOverlayHotkeyEvent(d_up, kb_state));
}

TEST(KioskRuntimeSwapTest, LogicalWriteProtectDecoupledFromHostReadOnly) {
    KioskTestModeGuard kiosk_mode(true); // Kiosk write protect exists only in kiosk mode
    const std::string disk_path = KioskHost::GetSessionDispatchImagePath() + "_wp_toggle_test.img";
    ASSERT_TRUE(WriteRawFloppyFileWithVolumeLabel(disk_path, 1440u * 1024u, "WP_TEST"));

    // Mount writable host image initially with logical write protection enabled
    ASSERT_TRUE(KioskMediaBridge::AppendAndSwapDisk(0, KioskHost::GetEmulatorPath(disk_path), false, /*write_protected=*/true));
    ASSERT_NE(nullptr, imageDiskList[0]);
    EXPECT_TRUE(FDC_IsWriteProtected(0));
    EXPECT_TRUE(imageDiskList[0]->kiosk_write_protected);
    EXPECT_FALSE(imageDiskList[0]->kiosk_host_readonly);

    // Logical WP can be disabled because host stream is writable
    EXPECT_TRUE(KioskMediaBridge::SetFloppyWriteProtect(0, false));
    EXPECT_FALSE(FDC_IsWriteProtected(0));
    EXPECT_FALSE(imageDiskList[0]->kiosk_write_protected);

    // Simulate a physically read-only host file: unlocking WP must fail and retain protection
    imageDiskList[0]->kiosk_host_readonly = true;
    EXPECT_TRUE(KioskMediaBridge::SetFloppyWriteProtect(0, true));
    EXPECT_FALSE(KioskMediaBridge::SetFloppyWriteProtect(0, false));
    EXPECT_TRUE(FDC_IsWriteProtected(0));
    EXPECT_TRUE(imageDiskList[0]->kiosk_write_protected);

    // Eject and verify active path clears while ejected
    EXPECT_TRUE(KioskMediaBridge::EjectDriveMedia(0, false));
    EXPECT_TRUE(KioskMediaBridge::GetActiveDiskPath(0).empty());

    KioskMediaBridge::DiscardEjectedMedia();
    for (int i = 0; i < MAX_SWAPPABLE_DISKS; ++i) {
        if (diskSwap[i] != NULL) {
            diskSwap[i]->Release();
            diskSwap[i] = NULL;
        }
    }
    KioskTestRemove(disk_path.c_str());
}

// The overlay hotkey only posts a request; Normal_Loop opens the overlay at its next slice
// boundary (Kiosk_ServiceSliceBoundary), never from a nested GFX_Events caller such as the
// debugger. An abort chosen in the overlay unwinds at that same boundary.
namespace {
int g_overlay_runs = 0;
bool g_overlay_aborts = false;
void KioskTestOverlayRunner() {
    ++g_overlay_runs;
    if (g_overlay_aborts) Kiosk_PostGuestShutdown(KioskShutdownReason::USER_OVERLAY_ABORT);
}
}

TEST(KioskSliceBoundaryTest, OverlayRequestRunsOnceAtTheBoundary) {
    Kiosk_ClearRuntimeOverlayRequest();
    Kiosk_ClearPendingGuestShutdown();
    Kiosk_SetRuntimeOverlayRunner(&KioskTestOverlayRunner);
    g_overlay_runs = 0;
    g_overlay_aborts = false;

    Kiosk_ServiceSliceBoundary(); // Nothing requested
    EXPECT_EQ(0, g_overlay_runs);

    Kiosk_RequestRuntimeOverlay();
    Kiosk_RequestRuntimeOverlay(); // A second press before the boundary is the same request
    EXPECT_EQ(0, g_overlay_runs);  // Posting never runs it inline
    Kiosk_ServiceSliceBoundary();
    EXPECT_EQ(1, g_overlay_runs);
    Kiosk_ServiceSliceBoundary();
    EXPECT_EQ(1, g_overlay_runs);

    // Quit to the menu from the overlay: the session unwinds right after it closes
    g_overlay_aborts = true;
    Kiosk_RequestRuntimeOverlay();
    bool unwound = false;
    try {
        Kiosk_ServiceSliceBoundary();
    } catch (const KioskGuestShutdownException& e) {
        unwound = (e.reason == KioskShutdownReason::USER_OVERLAY_ABORT);
    }
    EXPECT_TRUE(unwound);
    EXPECT_EQ(2, g_overlay_runs);
    EXPECT_EQ(KioskShutdownReason::NONE, Kiosk_GetPendingGuestShutdown());

    // A shutdown already posted (e.g. a port 0x8900 write) unwinds before the overlay opens
    g_overlay_aborts = false;
    Kiosk_PostGuestShutdown(KioskShutdownReason::PORT_8900_SHUTDOWN);
    Kiosk_RequestRuntimeOverlay();
    KioskShutdownReason raised = KioskShutdownReason::NONE;
    try {
        Kiosk_ServiceSliceBoundary();
    } catch (const KioskGuestShutdownException& e) {
        raised = e.reason;
    }
    EXPECT_EQ(KioskShutdownReason::PORT_8900_SHUTDOWN, raised);
    EXPECT_EQ(2, g_overlay_runs);
    Kiosk_ClearRuntimeOverlayRequest(); // As the shutdown handler does

    Kiosk_SetRuntimeOverlayRunner(nullptr);
    Kiosk_RequestRuntimeOverlay();
    Kiosk_ServiceSliceBoundary(); // No runner (headless): the request is dropped
    EXPECT_EQ(2, g_overlay_runs);
}

void swapInNextDisk(bool pressed); // Upstream's "swap disk" mapper actions (bios_disk.cpp)
void swapInPrevDisk(bool pressed);

// An ejected floppy must stay out: upstream's disk-swap action (and IMGMOUNT's InitializeDrive)
// walks the DriveManager chain and the swap list, so an eject that leaves the disk there lets
// upstream put it back while the kiosk still reports the drive as empty.
TEST(KioskMediaBridgeTest, EjectedFloppyStaysOutThroughUpstreamSwap) {
    KioskTestModeGuard kiosk_mode(true);
    const std::string base = KioskHost::GetSessionDispatchImagePath();
    const std::string disk1_path = base + "_shelf_disk1.img";
    const std::string disk2_path = base + "_shelf_disk2.img";
    ASSERT_TRUE(WriteRawFloppyFileWithVolumeLabel(disk1_path, 1440u * 1024u, "SHELF_ONE"));
    ASSERT_TRUE(WriteRawFloppyFileWithVolumeLabel(disk2_path, 1440u * 1024u, "SHELF_TWO"));
    const std::string emu1 = KioskHost::GetEmulatorPath(disk1_path);
    const std::string emu2 = KioskHost::GetEmulatorPath(disk2_path);

    // Two disks through A:, so upstream's swap has somewhere to go
    ASSERT_TRUE(KioskMediaBridge::AppendAndSwapDisk(0, emu1, false, false));
    ASSERT_TRUE(KioskMediaBridge::AppendAndSwapDisk(0, emu2, false, false));
    ASSERT_EQ(emu2, KioskMediaBridge::GetActiveDiskPath(0));
    const int slots_before = KioskMediaBridge::GetSlotCount(0);

    ASSERT_TRUE(KioskMediaBridge::EjectDriveMedia(0, false));
    EXPECT_EQ(nullptr, imageDiskList[0]);
    EXPECT_EQ(nullptr, Drives[0]);

    // Upstream's swap action must find nothing to put back on A:
    swapInNextDisk(true);
    EXPECT_EQ(nullptr, imageDiskList[0]);
    EXPECT_EQ(nullptr, Drives[0]);
    EXPECT_TRUE(KioskMediaBridge::GetActiveDiskPath(0).empty());
    // The overlay's caddy still lists both images
    EXPECT_EQ(slots_before, KioskMediaBridge::GetSlotCount(0));
    EXPECT_EQ(2u, KioskMediaBridge::GetDrivePaths(0).size());
    // The reverse swap must not scan below the emptied swap list
    swapInPrevDisk(true);
    EXPECT_GE(swapPosition, 0);
    EXPECT_EQ(nullptr, imageDiskList[0]);

    // A failed insert leaves the drive empty, so the ejected images stay shelved
    EXPECT_FALSE(KioskMediaBridge::AppendAndSwapDisk(0, KioskHost::GetEmulatorPath(base + "_shelf_missing.img"), false, false));
    swapInNextDisk(true);
    EXPECT_EQ(nullptr, imageDiskList[0]);
    EXPECT_EQ(nullptr, Drives[0]);
    EXPECT_EQ(slots_before, KioskMediaBridge::GetSlotCount(0));

    // Re-inserting an ejected image reuses it
    ASSERT_TRUE(KioskMediaBridge::AppendAndSwapDisk(0, emu1, false, false));
    EXPECT_EQ(emu1, KioskMediaBridge::GetActiveDiskPath(0));
    EXPECT_NE(nullptr, imageDiskList[0]);

    KioskMediaBridge::EjectDriveMedia(0, false);
    KioskMediaBridge::DiscardEjectedMedia();
    for (int i = 0; i < MAX_SWAPPABLE_DISKS; ++i) {
        if (diskSwap[i] != NULL) {
            diskSwap[i]->Release();
            diskSwap[i] = NULL;
        }
    }
    KioskTestRemove(disk1_path.c_str());
    KioskTestRemove(disk2_path.c_str());
}

// After BOOT (DOS kernel disabled) an IMGMOUNTed A: stays in DriveManager's chain and in
// Drives[]. Ejecting it must not leave Drives[] pointing at the shelved disk: a guest reboot runs
// DriveManager::UnmountDrive on every live Drives[] entry, which frees an unmanaged drive.
TEST(KioskMediaBridgeTest, ShelvedChainDiskIsNotLeftLiveAfterGuestBoot) {
    KioskTestModeGuard kiosk_mode(true);
    struct KernelDisabledGuard {
        bool saved = dos_kernel_disabled;
        KernelDisabledGuard() { dos_kernel_disabled = true; } // As after BOOT
        ~KernelDisabledGuard() { dos_kernel_disabled = saved; }
    } booted;
    const std::string disk_path = KioskHost::GetSessionDispatchImagePath() + "_shelf_chain.img";
    ASSERT_TRUE(WriteRawFloppyFileWithVolumeLabel(disk_path, 1440u * 1024u, "SHELF_CHN"));
    const std::string emu = KioskHost::GetEmulatorPath(disk_path);

    std::vector<std::string> opts;
    fatDrive* fd = new fatDrive(emu.c_str(), 0, 0, 0, 0, opts);
    ASSERT_TRUE(fd->created_successfully);
    DriveManager::AppendDisk(0, fd); // What IMGMOUNT A: did before BOOT
    Drives[0] = fd;
    imageDiskList[0] = fd->loadedDisk;
    imageDiskList[0]->Addref();
    ASSERT_EQ(1, DriveManager::GetDisksSize(0));

    ASSERT_TRUE(KioskMediaBridge::EjectDriveMedia(0, false));
    EXPECT_EQ(0, DriveManager::GetDisksSize(0)); // Shelved: upstream's swap can't reach it
    EXPECT_EQ(nullptr, Drives[0]);               // ...and nothing live points at it
    EXPECT_EQ(1, KioskMediaBridge::GetSlotCount(0));
    EXPECT_EQ(1u, KioskMediaBridge::GetDrivePaths(0).size());

    // A guest reboot drops the previous boot's ejected media
    if (Drives[0] != NULL) Drives[0] = NULL; // (would have been freed by the reboot's UnmountDrive)
    KioskMediaBridge::DiscardEjectedMedia();
    EXPECT_EQ(0, KioskMediaBridge::GetSlotCount(0));
    EXPECT_TRUE(KioskMediaBridge::GetDrivePaths(0).empty());
    KioskTestRemove(disk_path.c_str());
}

// Integrated DOS: an IMGMOUNTed A: plus a kiosk hot-swap make a two-disk DriveManager chain. The
// eject shelves the chain, upstream's swap action finds nothing, and re-inserting the first image
// brings the chain back and cycles to it.
TEST(KioskMediaBridgeTest, IntegratedDosChainIsShelvedAndRestoredOnReinsert) {
    KioskTestModeGuard kiosk_mode(true);
    ASSERT_FALSE(dos_kernel_disabled); // The test machine runs the integrated DOS kernel
    const std::string base = KioskHost::GetSessionDispatchImagePath();
    const std::string disk1_path = base + "_chain_disk1.img";
    const std::string disk2_path = base + "_chain_disk2.img";
    ASSERT_TRUE(WriteRawFloppyFileWithVolumeLabel(disk1_path, 1440u * 1024u, "CHAIN_ONE"));
    ASSERT_TRUE(WriteRawFloppyFileWithVolumeLabel(disk2_path, 1440u * 1024u, "CHAIN_TWO"));
    const std::string emu1 = KioskHost::GetEmulatorPath(disk1_path);
    const std::string emu2 = KioskHost::GetEmulatorPath(disk2_path);

    std::vector<std::string> opts;
    fatDrive* fd = new fatDrive(emu1.c_str(), 0, 0, 0, 0, opts); // What IMGMOUNT A: does
    ASSERT_TRUE(fd->created_successfully);
    DriveManager::AppendDisk(0, fd);
    DriveManager::InitializeDrive(0);
    ASSERT_EQ(fd, Drives[0]);

    ASSERT_TRUE(KioskMediaBridge::AppendAndSwapDisk(0, emu2, false, false)); // Joins the chain
    ASSERT_EQ(2, DriveManager::GetDisksSize(0));
    EXPECT_EQ(1, KioskMediaBridge::GetCurrentSlot(0));
    EXPECT_EQ(emu2, KioskMediaBridge::GetActiveDiskPath(0));

    ASSERT_TRUE(KioskMediaBridge::EjectDriveMedia(0, false));
    EXPECT_EQ(0, DriveManager::GetDisksSize(0));
    EXPECT_EQ(nullptr, Drives[0]);
    swapInNextDisk(true);
    EXPECT_EQ(nullptr, Drives[0]);
    EXPECT_EQ(nullptr, imageDiskList[0]);
    EXPECT_EQ(2, KioskMediaBridge::GetSlotCount(0));
    EXPECT_EQ(1, KioskMediaBridge::GetCurrentSlot(0));

    ASSERT_TRUE(KioskMediaBridge::AppendAndSwapDisk(0, emu1, false, false));
    EXPECT_EQ(2, DriveManager::GetDisksSize(0));
    EXPECT_EQ(0, KioskMediaBridge::GetCurrentSlot(0));
    EXPECT_EQ(fd, Drives[0]);
    EXPECT_EQ(emu1, KioskMediaBridge::GetActiveDiskPath(0));

    // Eject, then the guest IMGMOUNTs another image on A:: the caddy still offers the shelved two
    const std::string disk3_path = base + "_chain_disk3.img";
    ASSERT_TRUE(WriteRawFloppyFileWithVolumeLabel(disk3_path, 1440u * 1024u, "CHAIN_THR"));
    const std::string emu3 = KioskHost::GetEmulatorPath(disk3_path);
    ASSERT_TRUE(KioskMediaBridge::EjectDriveMedia(0, false));
    fatDrive* fd3 = new fatDrive(emu3.c_str(), 0, 0, 0, 0, opts);
    ASSERT_TRUE(fd3->created_successfully);
    DriveManager::AppendDisk(0, fd3);
    DriveManager::InitializeDrive(0);
    const std::vector<std::string> listed = KioskMediaBridge::GetDrivePaths(0);
    ASSERT_EQ(3u, listed.size());
    EXPECT_EQ(emu3, listed[0]);
    EXPECT_EQ(emu1, listed[1]);
    EXPECT_EQ(emu2, listed[2]);

    // A failed insert leaves the guest's replacement mounted and the ejected two on the shelf
    EXPECT_FALSE(KioskMediaBridge::AppendAndSwapDisk(0, base + "_chain_missing.img", false, false));
    EXPECT_EQ(fd3, Drives[0]);
    EXPECT_EQ(1, DriveManager::GetDisksSize(0));
    EXPECT_EQ(listed, KioskMediaBridge::GetDrivePaths(0));
    EXPECT_EQ(0, KioskMediaBridge::GetCurrentSlot(0));

    KioskMediaBridge::EjectDriveMedia(0, false);
    KioskMediaBridge::DiscardEjectedMedia();
    KioskTestRemove(disk1_path.c_str());
    KioskTestRemove(disk2_path.c_str());
    KioskTestRemove(disk3_path.c_str());
}

TEST(KioskRuntimeSwapTest, AtapiReadOnlyLookupDoesNotMutateAssignedDriveIndex) {
    ASSERT_TRUE(KioskMediaBridge::NotifyATAPIMediaChange(3 /* Drive D: */, 0.0));

    uint8_t sk = 0, asc = 0, ascq = 0;
    int loading_mode = -1;
    ASSERT_TRUE(KioskMediaBridge::GetATAPISense(3, sk, asc, ascq, loading_mode));

    // Read-only sense lookup for unmounted Drive E: must return false without hijacking D:
    EXPECT_FALSE(KioskMediaBridge::GetATAPISense(4 /* Drive E: */, sk, asc, ascq, loading_mode));

    // Drive D: must remain intact and queryable
    EXPECT_TRUE(KioskMediaBridge::GetATAPISense(3, sk, asc, ascq, loading_mode));
}

// ============================================================================
// Phase 5: Pre-Boot Shell & Big-Picture UI Unit Tests
// ============================================================================

TEST(KioskInputRouterTest, MapsKeyboardGamepadAndJoystickActions) {
    KioskInputRouter& router = KioskInputRouter::GetInstance();
    router.ClearPendingActions();

    // 1. Keyboard arrows + action keys
    SDL_Event ev;
    std::memset(&ev, 0, sizeof(ev));
    ev.type = SDL_KEYDOWN;
    ev.key.repeat = 0;

    ev.key.keysym.sym = SDLK_RIGHT;
    EXPECT_TRUE(router.ProcessSDLEvent(ev, false, 1000));
    ev.key.keysym.sym = SDLK_RETURN;
    EXPECT_TRUE(router.ProcessSDLEvent(ev, false, 1010));
    ev.key.keysym.sym = SDLK_c;
    EXPECT_TRUE(router.ProcessSDLEvent(ev, false, 1020));
    ev.key.keysym.sym = SDLK_v;
    EXPECT_TRUE(router.ProcessSDLEvent(ev, false, 1030));
    ev.key.keysym.sym = SDLK_f;
    EXPECT_TRUE(router.ProcessSDLEvent(ev, false, 1040));

    KioskInputAction act = KioskInputAction::NONE;
    ASSERT_TRUE(router.PollAction(act)); EXPECT_EQ(act, KioskInputAction::NAV_RIGHT);
    ASSERT_TRUE(router.PollAction(act)); EXPECT_EQ(act, KioskInputAction::ACTION_CONFIRM);
    ASSERT_TRUE(router.PollAction(act)); EXPECT_EQ(act, KioskInputAction::ACTION_CADDY_QUEUE);
    ASSERT_TRUE(router.PollAction(act)); EXPECT_EQ(act, KioskInputAction::ACTION_VIEW_TOGGLE);
    ASSERT_TRUE(router.PollAction(act)); EXPECT_EQ(act, KioskInputAction::ACTION_FAVORITE);
    EXPECT_FALSE(router.PollAction(act));

    // 2. Gamepad D-Pad, buttons, and analog stick deadzone/repeat
    std::memset(&ev, 0, sizeof(ev));
    ev.type = SDL_CONTROLLERBUTTONDOWN;
    ev.cbutton.button = SDL_CONTROLLER_BUTTON_DPAD_LEFT;
    EXPECT_TRUE(router.ProcessSDLEvent(ev, false, 2000));
    ev.cbutton.button = SDL_CONTROLLER_BUTTON_RIGHTSHOULDER;
    EXPECT_TRUE(router.ProcessSDLEvent(ev, false, 2010));

    ASSERT_TRUE(router.PollAction(act)); EXPECT_EQ(act, KioskInputAction::NAV_LEFT);
    ASSERT_TRUE(router.PollAction(act)); EXPECT_EQ(act, KioskInputAction::NAV_TAB_NEXT);

    // Analog stick inside deadzone -> ignored
    std::memset(&ev, 0, sizeof(ev));
    ev.type = SDL_CONTROLLERAXISMOTION;
    ev.caxis.axis = SDL_CONTROLLER_AXIS_LEFTX;
    ev.caxis.value = 5000;
    router.ProcessSDLEvent(ev, false, 3000);
    EXPECT_EQ(router.GetPendingActionCount(), 0u);

    // Analog stick past deadzone -> emits NAV_RIGHT immediately, then repeats after delay
    ev.caxis.value = 24000;
    router.ProcessSDLEvent(ev, false, 3000);
    ASSERT_TRUE(router.PollAction(act)); EXPECT_EQ(act, KioskInputAction::NAV_RIGHT);

    router.UpdateRepeat(3400);
    ASSERT_TRUE(router.PollAction(act)); EXPECT_EQ(act, KioskInputAction::NAV_RIGHT);

    // Release stick
    ev.caxis.value = 0;
    router.ProcessSDLEvent(ev, false, 3500);
    router.ClearPendingActions();

    // 3. Joystick hat
    std::memset(&ev, 0, sizeof(ev));
    ev.type = SDL_JOYHATMOTION;
    ev.jhat.value = SDL_HAT_UP;
    EXPECT_TRUE(router.ProcessSDLEvent(ev, false, 4000));
    ASSERT_TRUE(router.PollAction(act)); EXPECT_EQ(act, KioskInputAction::NAV_UP);
    ev.jhat.value = SDL_HAT_CENTERED;
    router.ProcessSDLEvent(ev, false, 4010);
}

TEST(KioskInputRouterTest, SuppressesLetterHotkeysDuringTextInput) {
    KioskInputRouter& router = KioskInputRouter::GetInstance();
    router.ClearPendingActions();

    SDL_Event ev;
    std::memset(&ev, 0, sizeof(ev));
    ev.type = SDL_KEYDOWN;
    ev.key.repeat = 0;

    // Letter hotkeys must NOT fire when an ImGui text input is focused
    ev.key.keysym.sym = SDLK_a;
    EXPECT_FALSE(router.ProcessSDLEvent(ev, true, 1000));
    ev.key.keysym.sym = SDLK_c;
    EXPECT_FALSE(router.ProcessSDLEvent(ev, true, 1010));
    ev.key.keysym.sym = SDLK_SPACE;
    EXPECT_FALSE(router.ProcessSDLEvent(ev, true, 1020));
    EXPECT_EQ(router.GetPendingActionCount(), 0u);

    // Escape and gamepad B still map to ACTION_BACK
    ev.key.keysym.sym = SDLK_ESCAPE;
    EXPECT_TRUE(router.ProcessSDLEvent(ev, true, 1030));
    KioskInputAction act = KioskInputAction::NONE;
    ASSERT_TRUE(router.PollAction(act));
    EXPECT_EQ(act, KioskInputAction::ACTION_BACK);
}

TEST(KioskCarouselTest, FiltersSortsAndNavigatesItems) {
    ASSERT_TRUE(KioskDatabase::GetInstance().Open(":memory:"));
    KioskManager::GetInstance().Initialize("", "");
    KioskManager::GetInstance().CancelWatchdog(); // COUNTDOWN_IDLE -> SHELL_INTERACTIVE

    MachineRecord mach;
    mach.id = "mach-carousel-1";
    mach.display_name = "Test 486 Rig";
    mach.archetype_id = KioskArchetypes::DX2_486;
    mach.archetype_tier = 4;
    mach.boot_mode = BootMode::INTEGRATED_DOS;
    ASSERT_TRUE(KioskDatabase::GetInstance().InsertMachine(mach));

    CatalogItemRecord g1;
    g1.id = "game-doom";
    g1.machine_id = mach.id;
    g1.item_type = "GAME";
    g1.title = "Doom II";
    g1.developer = "id Software";
    g1.guest_working_dir = "C:\\DOOM2";
    g1.guest_executable = "DOOM2.EXE";
    g1.is_favorite = false;
    ASSERT_TRUE(KioskDatabase::GetInstance().InsertCatalogItem(g1));

    CatalogItemRecord g2;
    g2.id = "game-keen";
    g2.machine_id = mach.id;
    g2.item_type = "GAME";
    g2.title = "Commander Keen 4";
    g2.developer = "id Software";
    g2.guest_working_dir = "C:\\KEEN4";
    g2.guest_executable = "KEEN4E.EXE";
    g2.is_favorite = true;
    ASSERT_TRUE(KioskDatabase::GetInstance().InsertCatalogItem(g2));

    CatalogItemRecord app1;
    app1.id = "app-wp";
    app1.machine_id = mach.id;
    app1.item_type = "APPLICATION";
    app1.title = "WordPerfect 5.1";
    app1.developer = "WordPerfect Corp";
    app1.guest_working_dir = "C:\\WP51";
    app1.guest_executable = "WP.EXE";
    ASSERT_TRUE(KioskDatabase::GetInstance().InsertCatalogItem(app1));

    KioskUI::GetInstance().InvalidateCatalogCache();
    KioskUI::GetInstance().EnsureCatalogCacheLoaded();

    // Verify filtering and favorites-first sorting
    std::vector<CatalogItemRecord> games = ViewCarousel::FilterAndSortCatalogItems(
        KioskUI::GetInstance().GetCachedItems(), "GAME", "");
    ASSERT_EQ(games.size(), 2u);
    EXPECT_EQ(games[0].id, "game-keen"); // Favorite comes first
    EXPECT_EQ(games[1].id, "game-doom");

    std::vector<CatalogItemRecord> search_res = ViewCarousel::FilterAndSortCatalogItems(
        KioskUI::GetInstance().GetCachedItems(), "GAME", "doom");
    ASSERT_EQ(search_res.size(), 1u);
    EXPECT_EQ(search_res[0].id, "game-doom");

    // Navigate with NAV_RIGHT, verify ACTION_CONTEXT_MENU opens/closes modal cleanly, then launch
    ViewCarousel& carousel = ViewCarousel::GetInstance();
    carousel.SetSearchFilter("");
    EXPECT_EQ(carousel.GetSelectedGameIndex(), 0);
    EXPECT_TRUE(carousel.HandleAction(KioskHubTab::GAMES, KioskInputAction::NAV_RIGHT));
    EXPECT_EQ(carousel.GetSelectedGameIndex(), 1);
    EXPECT_TRUE(carousel.HandleAction(KioskHubTab::GAMES, KioskInputAction::ACTION_CONTEXT_MENU));
    EXPECT_TRUE(carousel.IsContextModalOpen());
    EXPECT_TRUE(carousel.HandleAction(KioskHubTab::GAMES, KioskInputAction::ACTION_BACK));
    EXPECT_FALSE(carousel.IsContextModalOpen());
    EXPECT_TRUE(carousel.HandleAction(KioskHubTab::GAMES, KioskInputAction::ACTION_CONFIRM));
    EXPECT_EQ(KioskManager::GetInstance().GetState(), KioskState::STATE_SYNTHESIZE_LAUNCH);
    EXPECT_EQ(KioskManager::GetInstance().GetCurrentLaunchContext().catalog_item_id, "game-doom");

    KioskManager::GetInstance().Shutdown();
    KioskDatabase::GetInstance().Close();
}

TEST(KioskWizardTest, EnforcesArchetypeOsTierCompatibilityAndCreatesMachine) {
    ASSERT_TRUE(KioskDatabase::GetInstance().Open(":memory:"));

    // Add a floppy media record so we can verify installer caddy binding
    MediaPoolRecord floppy;
    floppy.id = "med-dos622-d1";
    floppy.file_path = "dos622_disk1.img";
    floppy.media_type = "FLOPPY_35_1440K";
    floppy.label_title = "MS-DOS 6.22 Disk 1";
    ASSERT_TRUE(KioskDatabase::GetInstance().InsertMedia(floppy));

    ViewWizard& wiz = ViewWizard::GetInstance();
    wiz.Reset();

    // 1. Select Tier 2 (286) and verify Windows 98 SE (Tier 5) is rejected
    ASSERT_TRUE(wiz.SelectArchetype(KioskArchetypes::AT_286));
    std::string err;
    EXPECT_FALSE(wiz.SelectOSDistribution("WIN98_SE", err));
    EXPECT_FALSE(err.empty());

    // 2. Upgrade to Tier 5 (Pentium 3dfx) and verify Windows 98 SE is accepted
    ASSERT_TRUE(wiz.SelectArchetype(KioskArchetypes::PENTIUM_3DFX));
    EXPECT_TRUE(wiz.SelectOSDistribution("WIN98_SE", err));
    EXPECT_TRUE(err.empty());

    // 3. Configure identity, REAL_HDD_BOOT, exclusive blank HDD creation, CHS geometry, and installer media
    std::string temp_dir = "/tmp/";
#if defined(_WIN32)
    if (const char* td = std::getenv("TEMP")) {
        temp_dir = td;
        if (!temp_dir.empty() && temp_dir.back() != '\\' && temp_dir.back() != '/') temp_dir += '\\';
    }
#endif
    const std::string temp_hdd = temp_dir + "kiosk_test_wizard_win98.img";
    KioskTestRemove(temp_hdd.c_str());

    wiz.SetDisplayName("My Win98 Voodoo Rig");
    wiz.SetBootMode(BootMode::REAL_HDD_BOOT);
    wiz.SetHddSizeMb(20);
    wiz.SetPrimaryHddPath(temp_hdd);
    wiz.SetCreateBlankHddOnDisk(true);
    wiz.SetInstallerFloppyMediaId(floppy.id);

    const std::string chs = ViewWizard::ComputeHddChsGeometry(20);
    EXPECT_FALSE(chs.empty());
    EXPECT_NE(chs.find(",16,63"), std::string::npos);

    ASSERT_TRUE(wiz.SetStep(WizardStep::STEP_REVIEW_CREATE));
    std::string created_id;
    ASSERT_TRUE(wiz.CommitMachine(created_id, err)) << err;
    EXPECT_FALSE(created_id.empty());

    // Attempting to create a blank HDD over an existing file must be refused (no truncation)
    std::string dup_chs;
    EXPECT_FALSE(ViewWizard::CreateBlankHddImage(temp_hdd, 20, dup_chs));

    // Verify persistence in SQLite
    MachineRecord persisted;
    ASSERT_TRUE(KioskDatabase::GetInstance().GetMachine(created_id, persisted));
    EXPECT_EQ(persisted.display_name, "My Win98 Voodoo Rig");
    EXPECT_EQ(persisted.archetype_id, KioskArchetypes::PENTIUM_3DFX);
    EXPECT_EQ(persisted.os_id, "WIN98_SE");
    EXPECT_EQ(persisted.boot_mode, BootMode::REAL_HDD_BOOT);
    EXPECT_EQ(persisted.primary_hdd_chs, chs);
    EXPECT_FALSE(persisted.os_installed);

    auto bindings = KioskDatabase::GetInstance().GetCaddyBindingsForMachine(created_id);
    ASSERT_EQ(bindings.size(), 1u);
    EXPECT_EQ(bindings[0].media_id, floppy.id);
    EXPECT_EQ(bindings[0].target_drive, "A");

    // Launching this newly created blank REAL_HDD_BOOT machine with bound installer media
    // must skip EnsureOneTimeAutoexecHook and boot Floppy Drive A: (BOOT -l a)
    KioskManager::GetInstance().Initialize("", "");
    ASSERT_TRUE(KioskManager::GetInstance().RequestLaunchMachine(created_id));
    std::string synth_conf;
    ASSERT_TRUE(KioskManager::GetInstance().SynthesizeAndPrepareLaunch(synth_conf));
    EXPECT_NE(std::string::npos, synth_conf.find("BOOT -l a"));
    EXPECT_EQ(std::string::npos, synth_conf.find("BOOT -l c"));

    KioskManager::GetInstance().Shutdown();
    KioskDatabase::GetInstance().Close();
    KioskTestRemove(temp_hdd.c_str());
}

TEST(KioskWizardTest, ImportedHddPreservesNativeGeometryAndRejectsInvalidBindings) {
    ASSERT_TRUE(KioskDatabase::GetInstance().Open(":memory:"));

    std::string temp_dir = "/tmp/";
#if defined(_WIN32)
    if (const char* td = std::getenv("TEMP")) {
        temp_dir = td;
        if (!temp_dir.empty() && temp_dir.back() != '\\' && temp_dir.back() != '/') temp_dir += '\\';
    }
#endif
    const std::string existing_hdd = temp_dir + "kiosk_test_imported_hdd.img";
    {
        KioskTestOfstream ofs(existing_hdd.c_str(), std::ios::binary | std::ios::trunc);
        std::vector<uint8_t> stub(512, 0);
        stub[510] = 0x55;
        stub[511] = 0xAA;
        ofs.write(reinterpret_cast<const char*>(stub.data()), static_cast<std::streamsize>(stub.size()));
    }

    ViewWizard& wiz = ViewWizard::GetInstance();
    wiz.Reset();
    ASSERT_TRUE(wiz.SelectArchetype(KioskArchetypes::DX2_486));
    wiz.SetDisplayName("Imported 486 Rig");
    wiz.SetBootMode(BootMode::REAL_HDD_BOOT);
    wiz.SetHddSizeMb(250);
    wiz.SetPrimaryHddPath(existing_hdd);
    wiz.SetCreateBlankHddOnDisk(false);

    // Nonexistent installer media ID must fail atomically without persisting an orphan machine
    wiz.SetInstallerFloppyMediaId("nonexistent-media-uuid");
    std::string id_fail, err;
    EXPECT_FALSE(wiz.CommitMachine(id_fail, err));
    EXPECT_TRUE(KioskDatabase::GetInstance().GetAllMachines().empty());

    // Valid import must succeed with empty primary_hdd_chs (preserving native geometry) and os_installed=true
    wiz.SetInstallerFloppyMediaId("");
    std::string id_ok;
    ASSERT_TRUE(wiz.CommitMachine(id_ok, err)) << err;
    MachineRecord persisted;
    ASSERT_TRUE(KioskDatabase::GetInstance().GetMachine(id_ok, persisted));
    EXPECT_TRUE(persisted.primary_hdd_chs.empty());
    EXPECT_TRUE(persisted.os_installed);

    // Optional explicit CHS override for imported HDD must be preserved without slider overwrite
    wiz.Reset();
    ASSERT_TRUE(wiz.SelectArchetype(KioskArchetypes::DX2_486));
    wiz.SetDisplayName("Imported Custom CHS Rig");
    wiz.SetBootMode(BootMode::REAL_HDD_BOOT);
    wiz.SetCreateBlankHddOnDisk(false);
    wiz.SetPrimaryHddPath(existing_hdd);
    wiz.SetCustomHddChsOverride("1015,16,63");
    wiz.SetHddSizeMb(250);
    std::string id_chs;
    ASSERT_TRUE(wiz.CommitMachine(id_chs, err)) << err;
    MachineRecord persisted_chs;
    ASSERT_TRUE(KioskDatabase::GetInstance().GetMachine(id_chs, persisted_chs));
    EXPECT_EQ(persisted_chs.primary_hdd_chs, "1015,16,63");

    // Atomic transaction test: 1st binding valid, 2nd binding invalid -> rolls back machine & 1st binding
    MediaPoolRecord valid_flp;
    valid_flp.id = "med-atomic-flp";
    valid_flp.file_path = "atomic_flp.img";
    valid_flp.media_type = "FLOPPY_35_1440K";
    valid_flp.label_title = "Atomic Floppy";
    ASSERT_TRUE(KioskDatabase::GetInstance().InsertMedia(valid_flp));

    MachineRecord atomic_mach;
    atomic_mach.id = "mach-atomic-rollback";
    atomic_mach.display_name = "Atomic Test";
    atomic_mach.archetype_id = KioskArchetypes::DX_386;
    atomic_mach.archetype_tier = 3;
    atomic_mach.boot_mode = BootMode::INTEGRATED_DOS;
    std::vector<CaddyBindingRecord> bad_bindings;
    CaddyBindingRecord good_b; good_b.media_id = valid_flp.id; good_b.target_drive = "A"; good_b.slot_order = 1;
    CaddyBindingRecord bad_b;  bad_b.media_id = "missing-cd-id"; bad_b.target_drive = "D"; bad_b.slot_order = 1;
    bad_bindings.push_back(good_b);
    bad_bindings.push_back(bad_b);
    EXPECT_FALSE(KioskDatabase::GetInstance().InsertMachineWithBindings(atomic_mach, bad_bindings));
    MachineRecord rollback_probe;
    EXPECT_FALSE(KioskDatabase::GetInstance().GetMachine(atomic_mach.id, rollback_probe));
    EXPECT_TRUE(KioskDatabase::GetInstance().GetCaddyBindingsForMachine(atomic_mach.id).empty());

    // Partitioned-but-unformatted HDD (0x55AA signature, no valid FAT) + CD-ROM on D: -> BOOT -el-torito D:
    MediaPoolRecord cd_rec;
    cd_rec.id = "med-eltorito-cd";
    cd_rec.file_path = "freedos_install.iso";
    cd_rec.media_type = "CDROM_ISO";
    cd_rec.label_title = "FreeDOS 1.3 LiveCD";
    ASSERT_TRUE(KioskDatabase::GetInstance().InsertMedia(cd_rec));

    MachineRecord unfmt_mach;
    unfmt_mach.id = "mach-unformatted-cd";
    unfmt_mach.display_name = "Unformatted CD Install Rig";
    unfmt_mach.archetype_id = KioskArchetypes::DX_386;
    unfmt_mach.archetype_tier = 3;
    unfmt_mach.boot_mode = BootMode::REAL_HDD_BOOT;
    unfmt_mach.os_installed = false;
    unfmt_mach.primary_hdd_path = existing_hdd; // has 0x55AA but no valid FAT BPB
    std::vector<CaddyBindingRecord> cd_bindings;
    CaddyBindingRecord cd_b; cd_b.media_id = cd_rec.id; cd_b.target_drive = "D"; cd_b.slot_order = 1;
    cd_bindings.push_back(cd_b);
    ASSERT_TRUE(KioskDatabase::GetInstance().InsertMachineWithBindings(unfmt_mach, cd_bindings));

    KioskManager::GetInstance().Initialize("", "");
    ASSERT_TRUE(KioskManager::GetInstance().RequestLaunchMachine(unfmt_mach.id));
    std::string cd_conf;
    ASSERT_TRUE(KioskManager::GetInstance().SynthesizeAndPrepareLaunch(cd_conf));
    EXPECT_NE(std::string::npos, cd_conf.find("BOOT -el-torito D:"));
    EXPECT_EQ(std::string::npos, cd_conf.find("BOOT -l c"));
    KioskManager::GetInstance().Shutdown();

    KioskDatabase::GetInstance().Close();
    KioskTestRemove(existing_hdd.c_str());
}

TEST(KioskInputRouterTest, ClearsHeldStickOnDisconnectAndSuppressesConfirmWhenFocused) {
    KioskInputRouter& router = KioskInputRouter::GetInstance();
    router.ClearPendingActions();

    // Deflect stick on controller instance 7
    SDL_Event ev;
    std::memset(&ev, 0, sizeof(ev));
    ev.type = SDL_CONTROLLERAXISMOTION;
    ev.caxis.which = 7;
    ev.caxis.axis = SDL_CONTROLLER_AXIS_LEFTX;
    ev.caxis.value = 24000;
    router.ProcessSDLEvent(ev, false, 1000, false, false);
    KioskInputAction act = KioskInputAction::NONE;
    ASSERT_TRUE(router.PollAction(act));
    EXPECT_EQ(act, KioskInputAction::NAV_RIGHT);

    // Physical release while actions are suppressed must clear held state so UpdateRepeat stops
    ev.caxis.value = 0;
    router.ProcessSDLEvent(ev, false, 1100, true /* suppress_actions */, false);
    router.UpdateRepeat(2000, false);
    EXPECT_EQ(router.GetPendingActionCount(), 0u);

    // Multi-controller same-direction test: controllers 7 and 8 both hold left;
    // disconnecting 7 must preserve 8's repeat!
    ev.caxis.which = 7;
    ev.caxis.value = -24000;
    router.ProcessSDLEvent(ev, false, 2100, false, false);
    ASSERT_TRUE(router.PollAction(act));
    EXPECT_EQ(act, KioskInputAction::NAV_LEFT);

    ev.caxis.which = 8;
    ev.caxis.value = -24000;
    router.ProcessSDLEvent(ev, false, 2150, false, false);
    ASSERT_TRUE(router.PollAction(act));
    EXPECT_EQ(act, KioskInputAction::NAV_LEFT);

    std::memset(&ev, 0, sizeof(ev));
    ev.type = SDL_CONTROLLERDEVICEREMOVED;
    ev.cdevice.which = 7;
    router.ProcessSDLEvent(ev, false, 2200, false, false);

    // Controller 8 must still emit NAV_LEFT on UpdateRepeat
    router.UpdateRepeat(2600, false);
    ASSERT_TRUE(router.PollAction(act));
    EXPECT_EQ(act, KioskInputAction::NAV_LEFT);

    // Disconnect controller 8 -> repeats stop
    ev.cdevice.which = 8;
    router.ProcessSDLEvent(ev, false, 2650, false, false);
    router.ClearPendingActions();
    router.UpdateRepeat(3000, false);
    EXPECT_EQ(router.GetPendingActionCount(), 0u);

    // Enter/A with suppress_confirm=true must NOT queue ACTION_CONFIRM
    std::memset(&ev, 0, sizeof(ev));
    ev.type = SDL_KEYDOWN;
    ev.key.keysym.sym = SDLK_RETURN;
    EXPECT_FALSE(router.ProcessSDLEvent(ev, false, 3100, false, true /* suppress_confirm */));
    EXPECT_EQ(router.GetPendingActionCount(), 0u);

    // Raw unmanaged joystick button 0 with suppress_confirm=true MUST still queue ACTION_CONFIRM
    std::memset(&ev, 0, sizeof(ev));
    ev.type = SDL_JOYBUTTONDOWN;
    ev.jbutton.which = 99;
    ev.jbutton.button = 0;
    EXPECT_TRUE(router.ProcessSDLEvent(ev, false, 3200, false, true /* suppress_confirm */));
    ASSERT_TRUE(router.PollAction(act));
    EXPECT_EQ(act, KioskInputAction::ACTION_CONFIRM);

    // Raw unmanaged joystick button 1 (ACTION_BACK) must pass through suppress_actions so
    // users can dismiss modals, while button 0/2 remain suppressed while a modal is open.
    ev.jbutton.button = 2;
    EXPECT_FALSE(router.ProcessSDLEvent(ev, false, 3210, true /* suppress_actions */, false));
    ev.jbutton.button = 1;
    EXPECT_TRUE(router.ProcessSDLEvent(ev, false, 3220, true /* suppress_actions */, false));
    ASSERT_TRUE(router.PollAction(act));
    EXPECT_EQ(act, KioskInputAction::ACTION_BACK);

    // Multi-joystick independent hat tracking: joystick 7 and joystick 8 both pressing RIGHT
    // must each produce NAV_RIGHT independently.
    std::memset(&ev, 0, sizeof(ev));
    ev.type = SDL_JOYHATMOTION;
    ev.jhat.which = 7;
    ev.jhat.hat = 0;
    ev.jhat.value = SDL_HAT_RIGHT;
    EXPECT_TRUE(router.ProcessSDLEvent(ev, false, 3300, false, false));
    ev.jhat.which = 8;
    EXPECT_TRUE(router.ProcessSDLEvent(ev, false, 3310, false, false));
    ASSERT_TRUE(router.PollAction(act)); EXPECT_EQ(act, KioskInputAction::NAV_RIGHT);
    ASSERT_TRUE(router.PollAction(act)); EXPECT_EQ(act, KioskInputAction::NAV_RIGHT);

    // Disconnect both joysticks to clear hat state
    std::memset(&ev, 0, sizeof(ev));
    ev.type = SDL_JOYDEVICEREMOVED;
    ev.jdevice.which = 7;
    router.ProcessSDLEvent(ev, false, 3320, false, false);
    ev.jdevice.which = 8;
    router.ProcessSDLEvent(ev, false, 3330, false, false);
}

TEST(KioskWizardTest, ValidatesChsOverrideCreatesParentDirsAndHandlesFormattedPendingInstall) {
    // 1. Strict CHS override validation (#23)
    std::string norm;
    EXPECT_TRUE(ViewWizard::ParseAndNormalizeChs("", norm));
    EXPECT_TRUE(norm.empty());
    EXPECT_TRUE(ViewWizard::ParseAndNormalizeChs("  1015 , 16 , 63  ", norm));
    EXPECT_EQ(norm, "1015,16,63");
    EXPECT_FALSE(ViewWizard::ParseAndNormalizeChs("abc", norm));
    EXPECT_FALSE(ViewWizard::ParseAndNormalizeChs("1,2,3 -fs fat", norm));
    EXPECT_FALSE(ViewWizard::ParseAndNormalizeChs("0,16,63", norm));
    EXPECT_FALSE(ViewWizard::ParseAndNormalizeChs("100,256,63", norm));
    EXPECT_FALSE(ViewWizard::ParseAndNormalizeChs("100,16,64", norm));

    // 2. Parent directory creation + distinct ALREADY_EXISTS status (#22)
    std::string temp_dir = "/tmp/";
#if defined(_WIN32)
    if (const char* td = std::getenv("TEMP")) {
        temp_dir = td;
        if (!temp_dir.empty() && temp_dir.back() != '\\' && temp_dir.back() != '/') temp_dir += '\\';
    }
#endif
    const std::string nested_dir = temp_dir + "kiosk_test_nested_dir";
    const std::string nested_hdd = nested_dir + "/nested_blank.img";
    KioskTestRemove(nested_hdd.c_str());

    std::string created_chs;
    EXPECT_EQ(ViewWizard::CreateBlankHddImageEx(nested_hdd, 20, created_chs), HddCreateStatus::OK);
    EXPECT_EQ(ViewWizard::CreateBlankHddImageEx(nested_hdd, 20, created_chs), HddCreateStatus::ALREADY_EXISTS);
    KioskTestRemove(nested_hdd.c_str());

    // 3. Formatted FAT HDD with !os_installed + bound installer media must still boot installer (#17)
    ASSERT_TRUE(KioskDatabase::GetInstance().Open(":memory:"));
    std::vector<uint8_t> fat_img;
    ASSERT_TRUE(BootInjector::GetInstance().BuildFat12ImageInMemory({}, fat_img));
    const std::string fmt_hdd = temp_dir + "kiosk_test_formatted_pending.img";
    {
        KioskTestOfstream ofs(fmt_hdd.c_str(), std::ios::binary | std::ios::trunc);
        ofs.write(reinterpret_cast<const char*>(fat_img.data()), static_cast<std::streamsize>(fat_img.size()));
    }

    MediaPoolRecord flp;
    flp.id = "med-pending-flp";
    flp.file_path = "dos_setup1.img";
    flp.media_type = "FLOPPY_35_1440K";
    flp.label_title = "DOS Setup 1";
    ASSERT_TRUE(KioskDatabase::GetInstance().InsertMedia(flp));

    MachineRecord mach;
    mach.id = "mach-formatted-pending";
    mach.display_name = "Interrupted Install Rig";
    mach.archetype_id = KioskArchetypes::DX_386;
    mach.archetype_tier = 3;
    mach.boot_mode = BootMode::REAL_HDD_BOOT;
    mach.os_installed = false;
    mach.primary_hdd_path = fmt_hdd;
    std::vector<CaddyBindingRecord> b_list;
    CaddyBindingRecord b; b.media_id = flp.id; b.target_drive = "A"; b.slot_order = 1;
    b_list.push_back(b);
    ASSERT_TRUE(KioskDatabase::GetInstance().InsertMachineWithBindings(mach, b_list));

    KioskManager::GetInstance().Initialize("", "");
    ASSERT_TRUE(KioskManager::GetInstance().RequestLaunchMachine(mach.id));
    std::string conf;
    ASSERT_TRUE(KioskManager::GetInstance().SynthesizeAndPrepareLaunch(conf));
    EXPECT_NE(std::string::npos, conf.find("BOOT -l a"));
    EXPECT_EQ(std::string::npos, conf.find("BOOT -l c"));
    KioskManager::GetInstance().Shutdown();
    KioskDatabase::GetInstance().Close();
    KioskTestRemove(fmt_hdd.c_str());
}

TEST(KioskCarouselTest, ValidatesDriveMediaCompatibilityAndComputesMaxSlotOrder) {
    EXPECT_TRUE(ViewCarousel::IsMediaCompatibleWithDrive("FLOPPY_35_1440K", "A"));
    EXPECT_TRUE(ViewCarousel::IsMediaCompatibleWithDrive("FLOPPY_525_360K", "B"));
    EXPECT_FALSE(ViewCarousel::IsMediaCompatibleWithDrive("CDROM_ISO", "A"));
    EXPECT_FALSE(ViewCarousel::IsMediaCompatibleWithDrive("CDROM_CUE", "B"));
    EXPECT_TRUE(ViewCarousel::IsMediaCompatibleWithDrive("CDROM_ISO", "D"));
    EXPECT_TRUE(ViewCarousel::IsMediaCompatibleWithDrive("CDROM_CUE", "E"));
    EXPECT_FALSE(ViewCarousel::IsMediaCompatibleWithDrive("FLOPPY_35_1440K", "D"));

    // Deleting slots 1 & 2 from [1,2,3,4] leaves [3,4] -> next slot for Drive A must be 5, not 3
    std::vector<CaddyBindingRecord> bindings;
    CaddyBindingRecord b3; b3.target_drive = "A"; b3.slot_order = 3; bindings.push_back(b3);
    CaddyBindingRecord b4; b4.target_drive = "A"; b4.slot_order = 4; bindings.push_back(b4);
    CaddyBindingRecord d1; d1.target_drive = "D"; d1.slot_order = 1; bindings.push_back(d1);
    EXPECT_EQ(ViewCarousel::ComputeNextSlotOrder(bindings, "A"), 5);
    EXPECT_EQ(ViewCarousel::ComputeNextSlotOrder(bindings, "D"), 2);
    EXPECT_EQ(ViewCarousel::ComputeNextSlotOrder(bindings, "B"), 1);
}

TEST(KioskWatchdogTest, ResolvesPreviewAndRendersAllShellStatesHeadless) {
    ASSERT_TRUE(KioskDatabase::GetInstance().Open(":memory:"));
    KioskManager::GetInstance().Initialize("", "");

    MachineRecord mach;
    mach.id = "mach-watchdog-1";
    mach.display_name = "My 1992 386 Rig";
    mach.archetype_id = KioskArchetypes::DX_386;
    mach.archetype_tier = 3;
    mach.boot_mode = BootMode::REAL_HDD_BOOT;
    ASSERT_TRUE(KioskDatabase::GetInstance().InsertMachine(mach));

    KioskConfigRecord cfg = KioskManager::GetInstance().GetConfig();
    cfg.default_boot_action = "SPECIFIC_MACHINE";
    cfg.default_target_uuid = mach.id;
    cfg.boot_timeout_sec = 25;
    cfg.theme_name = "crt_green";
    ASSERT_TRUE(KioskDatabase::GetInstance().UpdateConfig(cfg));
    ASSERT_TRUE(KioskManager::GetInstance().ReloadConfig());

    KioskUI& ui = KioskUI::GetInstance();
    ASSERT_TRUE(ui.InitializeContext());
    ui.InvalidateCatalogCache();
    ui.EnsureCatalogCacheLoaded();
    EXPECT_EQ(ui.GetThemePalette().name, "crt_green");

    ViewWatchdog& wd = ViewWatchdog::GetInstance();
    wd.RefreshPreview();
    EXPECT_EQ(wd.GetCachedPreview().title, "My 1992 386 Rig");
    EXPECT_EQ(wd.GetCachedPreview().boot_mode_badge, "REAL HDD BOOT");
    EXPECT_EQ(wd.GetCachedPreview().total_timeout_sec, 25);

    // Exercise full headless ImGui rendering across Watchdog, all 6 Hub tabs, and Runtime Overlay
    ui.NewFrame();
    ui.RenderCountdownBanner(12.5f);
    ui.RenderFrame();

    const KioskHubTab tabs[6] = {
        KioskHubTab::GAMES, KioskHubTab::APPLICATIONS, KioskHubTab::MACHINES,
        KioskHubTab::MEDIA_POOL, KioskHubTab::NEW_MACHINE, KioskHubTab::SETTINGS
    };
    for (int i = 0; i < 6; ++i) {
        ui.SetActiveTab(tabs[i]);
        ui.NewFrame();
        ui.RenderInteractiveShell();
        ui.RenderFrame();
    }

    // Verify ImGui keyboard+gamepad nav flags are cleared on carousel tabs and restored
    // when entering STATE_RUNTIME_OVERLAY or STATE_COUNTDOWN_IDLE (#25)
    ui.SetActiveTab(KioskHubTab::GAMES);
    ui.UpdateImGuiNavFlagsForState(KioskState::STATE_SHELL_INTERACTIVE);
    EXPECT_EQ(ImGui::GetIO().ConfigFlags & (ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad), 0);

    ui.UpdateImGuiNavFlagsForState(KioskState::STATE_RUNTIME_OVERLAY);
    EXPECT_NE(ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_NavEnableKeyboard, 0);
    EXPECT_NE(ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_NavEnableGamepad, 0);

    ui.ShowToast("Phase 5 Verification Toast", 2.0f);
    EXPECT_EQ(ui.GetActiveToastMessage(), "Phase 5 Verification Toast");

    KioskManager::GetInstance().Shutdown();
    KioskDatabase::GetInstance().Close();
}

// Part 24 (§9.1): on a first run (no machines) the countdown boots a synthetic integrated-DOS
// machine with no C: mounted, so the preview must not promise a C: drive.
TEST(KioskWatchdogTest, FirstRunPreviewDoesNotPromiseACDrive) {
    ASSERT_TRUE(KioskDatabase::GetInstance().Open(":memory:"));
    KioskManager::GetInstance().Initialize("", "");
    ASSERT_EQ("DEFAULT_DOSBOX", KioskManager::GetInstance().GetConfig().default_boot_action);

    KioskUI& ui = KioskUI::GetInstance();
    ASSERT_TRUE(ui.InitializeContext());
    ViewWatchdog& wd = ViewWatchdog::GetInstance();
    wd.RefreshPreview();
    EXPECT_EQ("Quick Start: Default DOSBox-X", wd.GetCachedPreview().title);
    EXPECT_EQ(std::string::npos, wd.GetCachedPreview().subtitle.find("C:"));

    KioskManager::GetInstance().Shutdown();
    KioskDatabase::GetInstance().Close();
}

// ============================================================================
// Phase 6: Non-Destructive FAT Disk Crawler, Shortcut & Icon Extractors
// ============================================================================

namespace {

void TestWriteLe16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
}

void TestWriteLe32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

uint8_t TestFat83Checksum(const uint8_t name11[11]) {
    uint8_t sum = 0;
    for (int i = 0; i < 11; ++i) {
        sum = static_cast<uint8_t>(((sum & 1u) ? 0x80u : 0u) + (sum >> 1) + name11[i]);
    }
    return sum;
}

void TestWriteDirEntry83(
    uint8_t* slot,
    const char name11[11],
    uint8_t attr,
    uint32_t first_cluster,
    uint32_t file_size
) {
    std::memset(slot, 0, 32);
    std::memcpy(slot, name11, 11);
    slot[11] = attr;
    TestWriteLe16(slot + 20, static_cast<uint16_t>((first_cluster >> 16) & 0xFFFFu));
    TestWriteLe16(slot + 26, static_cast<uint16_t>(first_cluster & 0xFFFFu));
    TestWriteLe32(slot + 28, file_size);
}

void TestWriteSingleLfnEntry(
    uint8_t* slot,
    const std::string& ascii_lfn,
    uint8_t short_checksum
) {
    std::memset(slot, 0xFF, 32);
    slot[0] = 0x41; // Last & first LFN entry (ord = 1 | 0x40)
    slot[11] = 0x0F;
    slot[12] = 0x00;
    slot[13] = short_checksum;
    slot[26] = 0x00;
    slot[27] = 0x00;

    uint16_t chars[13];
    for (int i = 0; i < 13; ++i) {
        if (static_cast<size_t>(i) < ascii_lfn.size()) {
            chars[i] = static_cast<uint8_t>(ascii_lfn[static_cast<size_t>(i)]);
        } else if (static_cast<size_t>(i) == ascii_lfn.size()) {
            chars[i] = 0x0000;
        } else {
            chars[i] = 0xFFFF;
        }
    }
    for (int k = 0; k < 5; ++k)  TestWriteLe16(slot + 1 + k * 2, chars[k]);
    for (int k = 0; k < 6; ++k)  TestWriteLe16(slot + 14 + k * 2, chars[5 + k]);
    for (int k = 0; k < 2; ++k)  TestWriteLe16(slot + 28 + k * 2, chars[11 + k]);
}

std::vector<uint8_t> BuildSynthetic4bppIconDib(int w, int h) {
    // 40-byte BITMAPINFOHEADER + 16*4 palette + XOR (4bpp) + AND (1bpp)
    const size_t xor_stride = ((static_cast<size_t>(w) * 4U + 31U) / 32U) * 4U;
    const size_t and_stride = ((static_cast<size_t>(w) + 31U) / 32U) * 4U;
    const size_t total = 40U + 64U + xor_stride * h + and_stride * h;
    std::vector<uint8_t> dib(total, 0);

    TestWriteLe32(dib.data() + 0, 40);
    TestWriteLe32(dib.data() + 4, static_cast<uint32_t>(w));
    TestWriteLe32(dib.data() + 8, static_cast<uint32_t>(h * 2));
    TestWriteLe16(dib.data() + 12, 1);
    TestWriteLe16(dib.data() + 14, 4);
    TestWriteLe32(dib.data() + 32, 16);

    // Palette entry 1 = bright red (B=0, G=0, R=255)
    dib[40 + 4 + 0] = 0x00;
    dib[40 + 4 + 1] = 0x00;
    dib[40 + 4 + 2] = 0xFF;

    // Fill XOR pixels with palette index 1
    std::memset(dib.data() + 104, 0x11, xor_stride * h);
    // Leave AND mask 0 (opaque), except top-left pixel transparent (bottom-up row h-1, bit 7)
    dib[104 + xor_stride * h + (h - 1) * and_stride] = 0x80;
    return dib;
}

std::vector<uint8_t> BuildSynthetic8bppIconDib(int w, int h) {
    const size_t xor_stride = ((static_cast<size_t>(w) * 8U + 31U) / 32U) * 4U;
    const size_t and_stride = ((static_cast<size_t>(w) + 31U) / 32U) * 4U;
    const size_t total = 40U + 256U * 4U + xor_stride * h + and_stride * h;
    std::vector<uint8_t> dib(total, 0);

    TestWriteLe32(dib.data() + 0, 40);
    TestWriteLe32(dib.data() + 4, static_cast<uint32_t>(w));
    TestWriteLe32(dib.data() + 8, static_cast<uint32_t>(h * 2));
    TestWriteLe16(dib.data() + 12, 1);
    TestWriteLe16(dib.data() + 14, 8);
    TestWriteLe32(dib.data() + 32, 256);

    // Palette entry 2 = bright green (B=0, G=255, R=0)
    dib[40 + 8 + 1] = 0xFF;
    std::memset(dib.data() + 40 + 1024, 0x02, xor_stride * h);
    return dib;
}

bool VerifyPngHeaderAndDimensions(const std::string& png_path, uint32_t expected_w, uint32_t expected_h) {
    std::FILE* f = KioskHost::OpenFile(png_path.c_str(), "rb");
    if (!f) return false;
    uint8_t hdr[24];
    size_t n = std::fread(hdr, 1, sizeof(hdr), f);
    std::fclose(f);
    if (n < 24) return false;
    static const uint8_t kSig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    if (std::memcmp(hdr, kSig, 8) != 0) return false;
    uint32_t w = (static_cast<uint32_t>(hdr[16]) << 24) | (static_cast<uint32_t>(hdr[17]) << 16) |
                 (static_cast<uint32_t>(hdr[18]) << 8) | hdr[19];
    uint32_t h = (static_cast<uint32_t>(hdr[20]) << 24) | (static_cast<uint32_t>(hdr[21]) << 16) |
                 (static_cast<uint32_t>(hdr[22]) << 8) | hdr[23];
    return (w == expected_w && h == expected_h);
}

// Helper to build a minimal MBR + FAT16 image on disk with custom directory layout
bool WriteSyntheticFat16HddImage(const std::string& out_path) {
    // 64 sectors MBR gap + 10000 sectors FAT16 partition (~5.1MB, > 4085 clusters)
    const uint32_t part_lba = 63;
    const uint32_t part_secs = 9000;
    const uint32_t total_secs = part_lba + part_secs;
    std::vector<uint8_t> img(static_cast<size_t>(total_secs) * 512U, 0);

    // 1. MBR at LBA 0
    img[510] = 0x55;
    img[511] = 0xAA;
    uint8_t* p0 = img.data() + 0x1BE;
    p0[0] = 0x80; // Active
    p0[4] = 0x06; // FAT16
    TestWriteLe32(p0 + 8, part_lba);
    TestWriteLe32(p0 + 12, part_secs);

    // 2. FAT16 VBR at part_lba: 1 sec/cluster, 1 reserved, 2 FATs x 36 secs, 256 root entries (16 secs)
    // Data sectors = 9000 - (1 + 72 + 16) = 8911 clusters (> 4085, < 65525 -> FAT16)
    uint8_t* vbr = img.data() + static_cast<size_t>(part_lba) * 512U;
    vbr[0] = 0xEB; vbr[1] = 0x3C; vbr[2] = 0x90;
    TestWriteLe16(vbr + 11, 512);
    vbr[13] = 1;
    TestWriteLe16(vbr + 14, 1);
    vbr[16] = 2;
    TestWriteLe16(vbr + 17, 256);
    TestWriteLe16(vbr + 19, static_cast<uint16_t>(part_secs));
    vbr[21] = 0xF8;
    TestWriteLe16(vbr + 22, 36);
    vbr[510] = 0x55; vbr[511] = 0xAA;

    const uint32_t fat_lba = part_lba + 1;
    const uint32_t root_lba = fat_lba + 72;
    const uint32_t data_lba = root_lba + 16;

    auto set_fat16 = [&](uint16_t clus, uint16_t val) {
        TestWriteLe16(img.data() + static_cast<size_t>(fat_lba) * 512U + clus * 2U, val);
    };
    auto clus_ptr = [&](uint16_t clus) -> uint8_t* {
        return img.data() + static_cast<size_t>(data_lba + (clus - 2)) * 512U;
    };

    set_fat16(0, 0xFFF8);
    set_fat16(1, 0xFFFF);

    // Root entries:
    //  - \DOS (cluster 2) -> pruned system dir
    //  - \DOOM2 (cluster 3) -> game dir with DOOM2.EXE (clus 4), SETUP.EXE (clus 5), DOS4GW.EXE (clus 6)
    //  - \MYAPP (cluster 7, with VFAT LFN "My Retro App") -> MYAPP.BAT (clus 8) calling CORE.EXE (clus 9)
    uint8_t* root = img.data() + static_cast<size_t>(root_lba) * 512U;
    TestWriteDirEntry83(root + 0,  "DOS        ", 0x10, 2, 0);
    TestWriteDirEntry83(root + 32, "DOOM2      ", 0x10, 3, 0);

    uint8_t lfn_short[11];
    std::memcpy(lfn_short, "MYAPP      ", 11);
    TestWriteSingleLfnEntry(root + 64, "My Retro App", TestFat83Checksum(lfn_short));
    TestWriteDirEntry83(root + 96, "MYAPP      ", 0x10, 7, 0);

    // Cluster 2 (\DOS): EDIT.COM (cluster 10) - should be pruned
    set_fat16(2, 0xFFFF);
    TestWriteDirEntry83(clus_ptr(2), "EDIT    COM", 0x20, 10, 16);
    set_fat16(10, 0xFFFF);
    std::memcpy(clus_ptr(10), "EDIT_DOS_UTILITY", 16);

    // Cluster 3 (\DOOM2): DOOM2.EXE (clus 4), SETUP.EXE (clus 5), DOS4GW.EXE (clus 6)
    set_fat16(3, 0xFFFF);
    TestWriteDirEntry83(clus_ptr(3) + 0,  "DOOM2   EXE", 0x20, 4, 256);
    TestWriteDirEntry83(clus_ptr(3) + 32, "SETUP   EXE", 0x20, 5, 128);
    TestWriteDirEntry83(clus_ptr(3) + 64, "DOS4GW  EXE", 0x20, 6, 128);

    set_fat16(4, 0xFFFF);
    uint8_t* doom = clus_ptr(4);
    doom[0] = 'M'; doom[1] = 'Z';
    TestWriteLe32(doom + 0x3C, 0x80);
    doom[0x80] = 'L'; doom[0x81] = 'E';
    std::memcpy(doom + 0x90, "Copyright (C) 1994 id Software.", 31);

    set_fat16(5, 0xFFFF);
    clus_ptr(5)[0] = 'M'; clus_ptr(5)[1] = 'Z';
    set_fat16(6, 0xFFFF);
    clus_ptr(6)[0] = 'M'; clus_ptr(6)[1] = 'Z';

    // Cluster 7 (\My Retro App): PLAY.BAT (clus 8) calling CORE.EXE (clus 9)
    set_fat16(7, 0xFFFF);
    const char* bat_txt = "@ECHO OFF\r\nCORE.EXE /VGA\r\n";
    TestWriteDirEntry83(clus_ptr(7) + 0,  "PLAY    BAT", 0x20, 8, static_cast<uint32_t>(std::strlen(bat_txt)));
    TestWriteDirEntry83(clus_ptr(7) + 32, "CORE    EXE", 0x20, 9, 128);
    set_fat16(8, 0xFFFF);
    std::memcpy(clus_ptr(8), bat_txt, std::strlen(bat_txt));
    set_fat16(9, 0xFFFF);
    clus_ptr(9)[0] = 'M'; clus_ptr(9)[1] = 'Z';

    std::FILE* f = KioskHost::OpenFile(out_path.c_str(), "wb");
    if (!f) return false;
    size_t written = std::fwrite(img.data(), 1, img.size(), f);
    std::fclose(f);
    return written == img.size();
}

} // anonymous namespace

TEST(KioskCrawlerTest, Fat12SuperfloppyAndReadOnlyVfs) {
    // Synthesize a valid 1.44MB FAT12 dispatch floppy via BootInjector
    std::string img_path = KioskHost::GetSessionDispatchImagePath() + ".fat12.img";
    std::string bat = "@ECHO OFF\r\nECHO HELLO FAT12\r\n";
    DispatchFileEntry dfe;
    dfe.filename_8_3 = "KIOSKGO.BAT";
    dfe.data.assign(bat.begin(), bat.end());
    std::vector<uint8_t> fat12_bytes;
    ASSERT_TRUE(BootInjector::GetInstance().BuildFat12ImageInMemory({dfe}, fat12_bytes));
    std::FILE* f = KioskHost::OpenFile(img_path.c_str(), "wb");
    ASSERT_NE(f, nullptr);
    ASSERT_EQ(std::fwrite(fat12_bytes.data(), 1, fat12_bytes.size(), f), fat12_bytes.size());
    std::fclose(f);

    FatReadOnlyVfs vfs;
    ASSERT_TRUE(vfs.OpenImageFile(img_path));
    EXPECT_TRUE(vfs.IsWriteProtected());
    EXPECT_EQ(vfs.GetFilesystemType(), FilesystemType::FAT12);
    EXPECT_EQ(vfs.GetPartitionLbaStart(), 0u);

    FatDirEntry entry;
    ASSERT_TRUE(vfs.FindPath("C:\\KIOSKGO.BAT", entry));
    EXPECT_FALSE(entry.is_directory);
    std::vector<uint8_t> content;
    ASSERT_TRUE(vfs.ReadFile(entry, content));
    std::string text(reinterpret_cast<const char*>(content.data()), content.size());
    EXPECT_NE(text.find("HELLO FAT12"), std::string::npos);

    vfs.Close();
    KioskTestRemove(img_path.c_str());
}

TEST(KioskCrawlerTest, Fat16MbrVfatLfnPruningAndScoring) {
    KioskDatabase::GetInstance().Open(":memory:");
    const std::string hdd_path = KioskHost::GetSessionDispatchImagePath() + ".fat16.img";
    ASSERT_TRUE(WriteSyntheticFat16HddImage(hdd_path));

    FatReadOnlyVfs vfs;
    ASSERT_TRUE(vfs.OpenImageFile(hdd_path));
    EXPECT_EQ(vfs.GetFilesystemType(), FilesystemType::FAT16);
    EXPECT_EQ(vfs.GetPartitionLbaStart(), 63u);

    // Verify VFAT LFN reconstruction
    FatDirEntry lfn_dir;
    ASSERT_TRUE(vfs.FindPath("C:\\My Retro App", lfn_dir));
    EXPECT_TRUE(lfn_dir.is_directory);
    EXPECT_EQ(lfn_dir.name, "My Retro App");
    EXPECT_EQ(lfn_dir.short_name, "MYAPP");

    // Run full crawler on the synthetic image
    std::vector<ImageCrawler::CrawlResult> found = ImageCrawler::ScanMountedVfs(KioskDatabase::GetInstance(), vfs);
    ASSERT_EQ(found.size(), 2U);

    bool saw_doom = false;
    bool saw_bat = false;
    for (size_t i = 0; i < found.size(); ++i) {
        EXPECT_NE(found[i].executable, "EDIT.COM");
        EXPECT_NE(found[i].executable, "SETUP.EXE");
        EXPECT_NE(found[i].executable, "DOS4GW.EXE");
        if (found[i].executable == "DOOM2.EXE") {
            saw_doom = true;
            EXPECT_EQ(found[i].release_year, 1994);
            EXPECT_EQ(found[i].developer, "id Software");
        }
        if (found[i].executable == "PLAY.BAT") {
            saw_bat = true;
            EXPECT_EQ(found[i].working_dir, "C:\\My Retro App");
        }
    }
    EXPECT_TRUE(saw_doom);
    EXPECT_TRUE(saw_bat);

    vfs.Close();
    KioskTestRemove(hdd_path.c_str());
    KioskDatabase::GetInstance().Close();
}

TEST(KioskCrawlerTest, Fat32MbrClusterChainAndCycleProtection) {
    // Build a minimal in-memory FAT32 disk image (via imageDiskMemory or temp file)
    // FAT32 requires >= 65525 clusters. We create a sparse/small raw file of 300 sectors
    // with BPB reporting 70000 clusters so FatReadOnlyVfs classifies FAT32 without allocating 35MB.
    const std::string img_path = KioskHost::GetSessionDispatchImagePath() + ".fat32.img";
    const uint32_t part_lba = 32;
    const uint32_t rsvd_secs = 32;
    const uint32_t fat_secs = 16;
    const uint32_t data_lba = part_lba + rsvd_secs + fat_secs; // 80
    std::vector<uint8_t> img(200U * 512U, 0);

    // MBR
    img[510] = 0x55; img[511] = 0xAA;
    img[0x1BE + 0] = 0x80;
    img[0x1BE + 4] = 0x0C; // FAT32 LBA
    TestWriteLe32(img.data() + 0x1BE + 8, part_lba);
    TestWriteLe32(img.data() + 0x1BE + 12, 70100);

    // FAT32 VBR
    uint8_t* vbr = img.data() + part_lba * 512U;
    vbr[0] = 0xEB; vbr[1] = 0x58; vbr[2] = 0x90;
    TestWriteLe16(vbr + 11, 512);
    vbr[13] = 1;
    TestWriteLe16(vbr + 14, rsvd_secs);
    vbr[16] = 1; // 1 FAT
    TestWriteLe16(vbr + 17, 0); // FAT32 root entries = 0
    TestWriteLe32(vbr + 32, 70100);
    TestWriteLe32(vbr + 36, fat_secs);
    TestWriteLe32(vbr + 44, 2); // Root cluster = 2
    vbr[510] = 0x55; vbr[511] = 0xAA;

    // FAT32 table at part_lba + rsvd_secs
    uint8_t* fat = img.data() + (part_lba + rsvd_secs) * 512U;
    TestWriteLe32(fat + 0 * 4, 0x0FFFFFF8u);
    TestWriteLe32(fat + 1 * 4, 0x0FFFFFFFu);
    TestWriteLe32(fat + 2 * 4, 0x0FFFFFFFu); // Root dir ends after cluster 2
    TestWriteLe32(fat + 3 * 4, 4);           // GOOD.TXT: cluster 3 -> cluster 4 -> EOC
    TestWriteLe32(fat + 4 * 4, 0x0FFFFFFFu);
    TestWriteLe32(fat + 5 * 4, 6);           // LOOP.BIN: cluster 5 -> 6 -> 5 (intentional cycle!)
    TestWriteLe32(fat + 6 * 4, 5);

    // Root dir at cluster 2 (data_lba + 0)
    uint8_t* root = img.data() + data_lba * 512U;
    TestWriteDirEntry83(root + 0,  "GOOD    TXT", 0x20, 3, 600);
    TestWriteDirEntry83(root + 32, "LOOP    BIN", 0x20, 5, 4096);

    // Cluster 3 + Cluster 4 payload
    std::memset(img.data() + (data_lba + 1) * 512U, 'A', 512);
    std::memset(img.data() + (data_lba + 2) * 512U, 'B', 512);

    std::FILE* f = KioskHost::OpenFile(img_path.c_str(), "wb");
    ASSERT_NE(f, nullptr);
    ASSERT_EQ(std::fwrite(img.data(), 1, img.size(), f), img.size());
    std::fclose(f);

    FatReadOnlyVfs vfs;
    ASSERT_TRUE(vfs.OpenImageFile(img_path));
    EXPECT_EQ(vfs.GetFilesystemType(), FilesystemType::FAT32);

    FatDirEntry good_entry;
    ASSERT_TRUE(vfs.FindPath("\\GOOD.TXT", good_entry));
    std::vector<uint8_t> good_data;
    ASSERT_TRUE(vfs.ReadFile(good_entry, good_data));
    ASSERT_EQ(good_data.size(), 600U);
    EXPECT_EQ(good_data[0], 'A');
    EXPECT_EQ(good_data[512], 'B');

    // Cycle-protected read terminates cleanly after 2 unique clusters (1024 bytes)
    // and reports false because fewer than file_size (4096) bytes were readable.
    FatDirEntry loop_entry;
    ASSERT_TRUE(vfs.FindPath("\\LOOP.BIN", loop_entry));
    std::vector<uint8_t> loop_data;
    EXPECT_FALSE(vfs.ReadFile(loop_entry, loop_data));
    EXPECT_EQ(loop_data.size(), 1024U);

    vfs.Close();
    KioskTestRemove(img_path.c_str());
}

TEST(KioskCrawlerTest, Dos4gwStubStrippingFingerprintAndSignatureMatch) {
    KioskDatabase::GetInstance().Open(":memory:");

    // Build two synthetic 32KB EXEs with an IDENTICAL 26KB DOS/4GW stub,
    // differing only in their embedded LE payload at offset 26624 (0x6800).
    const size_t stub_size = 26624;
    std::vector<uint8_t> exe_a(stub_size + 4096, 0x90);
    exe_a[0] = 'M'; exe_a[1] = 'Z';
    TestWriteLe16(exe_a.data() + 0x02, 0);
    TestWriteLe16(exe_a.data() + 0x04, static_cast<uint16_t>(stub_size / 512));
    TestWriteLe32(exe_a.data() + 0x3C, static_cast<uint32_t>(stub_size));
    std::memcpy(exe_a.data() + 0x100, "DOS/4GW Protected Mode Run-time", 31);

    std::vector<uint8_t> exe_b = exe_a;

    // Distinct LE payloads
    exe_a[stub_size] = 'L'; exe_a[stub_size + 1] = 'E';
    std::memcpy(exe_a.data() + stub_size + 16, "DOOM_II_ENGINE_CODE", 19);

    exe_b[stub_size] = 'L'; exe_b[stub_size + 1] = 'E';
    std::memcpy(exe_b.data() + stub_size + 16, "DUKE3D_BUILD_ENGINE", 19);

    ExecutableFingerprint fp_a, fp_b;
    ASSERT_TRUE(SignatureMatcher::ComputeExecutableFingerprint(exe_a.data(), exe_a.size(), "GAME.EXE", fp_a));
    ASSERT_TRUE(SignatureMatcher::ComputeExecutableFingerprint(exe_b.data(), exe_b.size(), "GAME.EXE", fp_b));

    EXPECT_EQ(fp_a.format, KioskExecFormat::DOS_LE);
    EXPECT_TRUE(fp_a.has_dos_extender_stub);
    EXPECT_EQ(fp_a.payload_offset, stub_size);
    EXPECT_NE(fp_a.header_crc32, fp_b.header_crc32);

    // Register fp_a in software_signatures and confirm Tier 1 match
    SoftwareSignatureRecord sig;
    sig.exec_filename = "GAME.EXE";
    sig.file_size_bytes = static_cast<int64_t>(exe_a.size());
    sig.header_crc32 = fp_a.header_crc32;
    sig.detected_title = "DOOM II: Hell on Earth";
    sig.item_type = "GAME";
    sig.recommended_archetype = KioskArchetypes::DX2_486;
    ASSERT_TRUE(KioskDatabase::GetInstance().InsertSoftwareSignature(sig));

    SoftwareSignatureRecord matched;
    EXPECT_TRUE(SignatureMatcher::MatchSignature(KioskDatabase::GetInstance(), "C:\\DOOM2\\game.exe", fp_a, matched));
    EXPECT_EQ(matched.detected_title, "DOOM II: Hell on Earth");
    EXPECT_FALSE(SignatureMatcher::MatchSignature(KioskDatabase::GetInstance(), "C:\\DUKE3D\\game.exe", fp_b, matched));

    KioskDatabase::GetInstance().Close();
}

TEST(KioskCrawlerTest, Win31GrpParserAndEmbeddedIcon) {
    // Build a minimal valid native Windows 3.1 "PMCC" .GRP buffer (34-byte GROUPHEADER + rgiItems[])
    // with 1 item + 16x16 embedded 4bpp icon
    std::vector<uint8_t> grp(512, 0);
    std::memcpy(grp.data(), "PMCC", 4);
    TestWriteLe16(grp.data() + 6, static_cast<uint16_t>(grp.size()));
    TestWriteLe16(grp.data() + 22, 40); // pName = offset 40 ("Games")
    TestWriteLe16(grp.data() + 30, 0);  // wReserved = 0
    TestWriteLe16(grp.data() + 32, 1);  // cItems = 1
    TestWriteLe16(grp.data() + 34, 64); // rgiItems[0] = offset 64

    std::memcpy(grp.data() + 40, "Games", 6);

    // Win31ItemData at offset 64 (24 bytes)
    uint8_t* it = grp.data() + 64;
    TestWriteLe16(it + 4, 0);    // iIcon
    TestWriteLe16(it + 6, 12);   // cbHeader
    TestWriteLe16(it + 8, 32);   // cbANDPlane (16x16 @ 1bpp = 32 bytes)
    TestWriteLe16(it + 10, 128); // cbXORPlane (16x16 @ 4bpp = 128 bytes)
    TestWriteLe16(it + 12, 160); // pHeader
    TestWriteLe16(it + 14, 172); // pANDPlane
    TestWriteLe16(it + 16, 204); // pXORPlane
    TestWriteLe16(it + 18, 96);  // pName
    TestWriteLe16(it + 20, 112); // pCommand
    TestWriteLe16(it + 22, 140); // pIconPath

    std::memcpy(grp.data() + 96, "Civilization", 13);
    std::memcpy(grp.data() + 112, "C:\\CIV\\CIV.EXE /VGA", 20);
    std::memcpy(grp.data() + 140, "C:\\CIV\\CIV.EXE", 15);

    // CURSORSHAPE header at 160: w=16, h=16, widthBytes=8, planes=1, bpp=4
    TestWriteLe16(grp.data() + 164, 16);
    TestWriteLe16(grp.data() + 166, 16);
    TestWriteLe16(grp.data() + 168, 8);
    grp[170] = 1;
    grp[171] = 4;
    std::memset(grp.data() + 204, 0x99, 128); // Bright red pixels

    std::vector<Win31GrpItem> items;
    ASSERT_TRUE(ImageCrawler::ParseWin31GrpBuffer(grp.data(), grp.size(), items));
    ASSERT_EQ(items.size(), 1U);
    EXPECT_EQ(items[0].group_title, "Games");
    EXPECT_EQ(items[0].title, "Civilization");
    EXPECT_EQ(items[0].executable, "C:\\CIV\\CIV.EXE");
    EXPECT_EQ(items[0].arguments, "/VGA");
    EXPECT_EQ(items[0].embedded_icon_w, 16);
    EXPECT_EQ(items[0].embedded_icon_h, 16);
    EXPECT_EQ(items[0].embedded_rgba.size(), 16U * 16U * 4U);

    const std::string out_png = KioskHost::GetSessionDispatchImagePath() + ".grp.png";
    ASSERT_TRUE(ImageCrawler::WriteRgbaPng(out_png, 16, 16, items[0].embedded_rgba));
    EXPECT_TRUE(VerifyPngHeaderAndDimensions(out_png, 16, 16));
    KioskTestRemove(out_png.c_str());
}

TEST(KioskCrawlerTest, Win9xLnkParserAnsiAndUnicode) {
    // Build a valid [MS-SHLLINK] .LNK buffer with IDList + LinkInfo + Unicode StringData
    std::vector<uint8_t> lnk(0x4C, 0);
    TestWriteLe32(lnk.data() + 0, 0x4C);
    static const uint8_t kClsid[16] = {
        0x01, 0x14, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00,
        0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46
    };
    std::memcpy(lnk.data() + 4, kClsid, 16);
    // Flags: HasIDList(0x01) | HasLinkInfo(0x02) | HasWorkingDir(0x10) | HasArgs(0x20) | HasIcon(0x40) | IsUnicode(0x80)
    TestWriteLe32(lnk.data() + 0x14, 0x01u | 0x02u | 0x10u | 0x20u | 0x40u | 0x80u);
    TestWriteLe32(lnk.data() + 0x38, 2); // IconIndex = 2

    // Dummy 4-byte IDList
    lnk.push_back(0x04); lnk.push_back(0x00);
    lnk.insert(lnk.end(), 4, 0x00);

    // LinkInfo block with LocalBasePath = "C:\\GRIM\\GRIM.EXE"
    const std::string base_path = "C:\\GRIM\\GRIM.EXE";
    const uint32_t li_hdr_sz = 0x1C;
    const uint32_t li_sz = li_hdr_sz + static_cast<uint32_t>(base_path.size()) + 2;
    size_t li_pos = lnk.size();
    lnk.resize(li_pos + li_sz, 0);
    TestWriteLe32(lnk.data() + li_pos + 0, li_sz);
    TestWriteLe32(lnk.data() + li_pos + 4, li_hdr_sz);
    TestWriteLe32(lnk.data() + li_pos + 8, 0x01u); // VolumeIDAndLocalBasePath
    TestWriteLe32(lnk.data() + li_pos + 16, li_hdr_sz);
    TestWriteLe32(lnk.data() + li_pos + 24, li_hdr_sz + static_cast<uint32_t>(base_path.size()) + 1);
    std::memcpy(lnk.data() + li_pos + li_hdr_sz, base_path.c_str(), base_path.size() + 1);

    auto append_u16_str = [&](const std::string& s) {
        size_t p = lnk.size();
        lnk.resize(p + 2 + s.size() * 2, 0);
        TestWriteLe16(lnk.data() + p, static_cast<uint16_t>(s.size()));
        for (size_t i = 0; i < s.size(); ++i) {
            lnk[p + 2 + i * 2] = static_cast<uint8_t>(s[i]);
        }
    };
    append_u16_str("C:\\GRIM");
    append_u16_str("-fullscreen");
    append_u16_str("C:\\GRIM\\GRIM.ICO");

    Win9xLnkInfo info;
    ASSERT_TRUE(ImageCrawler::ParseWin9xLnkBuffer(lnk.data(), lnk.size(), info));
    EXPECT_EQ(info.target_path, "C:\\GRIM\\GRIM.EXE");
    EXPECT_EQ(info.working_dir, "C:\\GRIM");
    EXPECT_EQ(info.arguments, "-fullscreen");
    EXPECT_EQ(info.icon_location, "C:\\GRIM\\GRIM.ICO");
    EXPECT_EQ(info.icon_index, 2);
}

TEST(KioskCrawlerTest, NeAndPeIconExtractionSelectsBestVariant) {
    const std::vector<uint8_t> dib_16x16 = BuildSynthetic4bppIconDib(16, 16);
    const std::vector<uint8_t> dib_32x32 = BuildSynthetic8bppIconDib(32, 32);

    // --- 1. Synthetic 16-bit NE executable with RT_GROUP_ICON (16x16 4bpp + 32x32 8bpp) ---
    std::vector<uint8_t> ne(8192, 0);
    ne[0] = 'M'; ne[1] = 'Z';
    TestWriteLe32(ne.data() + 0x3C, 0x80);
    ne[0x80] = 'N'; ne[0x81] = 'E';
    TestWriteLe16(ne.data() + 0x80 + 0x24, 0x40); // ne_rsrctab = 0xC0

    // Resource table at 0xC0, align_shift = 4 (16-byte alignment)
    size_t rt = 0xC0;
    TestWriteLe16(ne.data() + rt, 4);
    size_t p = rt + 2;
    // Type 0x800E (RT_GROUP_ICON), count = 1, offset = 0x200 >> 4 = 0x20, len = 0x40 >> 4 = 4
    TestWriteLe16(ne.data() + p + 0, 0x800Eu);
    TestWriteLe16(ne.data() + p + 2, 1);
    p += 8;
    TestWriteLe16(ne.data() + p + 0, 0x20);
    TestWriteLe16(ne.data() + p + 2, 4);
    TestWriteLe16(ne.data() + p + 6, 0x8001u);
    p += 12;

    // Type 0x8003 (RT_ICON), count = 2 (ID 1 = 16x16 at 0x400, ID 2 = 32x32 at 0x800)
    TestWriteLe16(ne.data() + p + 0, 0x8003u);
    TestWriteLe16(ne.data() + p + 2, 2);
    p += 8;
    TestWriteLe16(ne.data() + p + 0, 0x40);
    TestWriteLe16(ne.data() + p + 2, static_cast<uint16_t>((dib_16x16.size() + 15) >> 4));
    TestWriteLe16(ne.data() + p + 6, 0x8001u);
    p += 12;
    TestWriteLe16(ne.data() + p + 0, 0x80);
    TestWriteLe16(ne.data() + p + 2, static_cast<uint16_t>((dib_32x32.size() + 15) >> 4));
    TestWriteLe16(ne.data() + p + 6, 0x8002u);

    // GRPICONDIR at 0x200 listing both variants (should pick 32x32 8bpp ID 2)
    TestWriteLe16(ne.data() + 0x200 + 0, 0);
    TestWriteLe16(ne.data() + 0x200 + 2, 1);
    TestWriteLe16(ne.data() + 0x200 + 4, 2);
    // Entry 0: 16x16 4bpp -> nID = 1
    ne[0x206 + 0] = 16; ne[0x206 + 1] = 16; ne[0x206 + 2] = 16;
    TestWriteLe16(ne.data() + 0x206 + 6, 4);
    TestWriteLe16(ne.data() + 0x206 + 12, 1);
    // Entry 1: 32x32 8bpp -> nID = 2
    ne[0x206 + 14 + 0] = 32; ne[0x206 + 14 + 1] = 32;
    TestWriteLe16(ne.data() + 0x206 + 14 + 6, 8);
    TestWriteLe16(ne.data() + 0x206 + 14 + 12, 2);

    std::memcpy(ne.data() + 0x400, dib_16x16.data(), dib_16x16.size());
    std::memcpy(ne.data() + 0x800, dib_32x32.data(), dib_32x32.size());

    const std::string ne_png = KioskHost::GetSessionDispatchImagePath() + ".ne.png";
    ASSERT_TRUE(ImageCrawler::ExtractPeNeIcon(ne.data(), ne.size(), ne_png));
    EXPECT_TRUE(VerifyPngHeaderAndDimensions(ne_png, 32, 32));
    KioskTestRemove(ne_png.c_str());

    // --- 2. Synthetic 32-bit PE executable with .rsrc section containing RT_ICON (32x32 8bpp) ---
    std::vector<uint8_t> pe(8192, 0);
    pe[0] = 'M'; pe[1] = 'Z';
    TestWriteLe32(pe.data() + 0x3C, 0x80);
    pe[0x80] = 'P'; pe[0x81] = 'E';
    TestWriteLe16(pe.data() + 0x80 + 6, 1);    // NumberOfSections = 1
    TestWriteLe16(pe.data() + 0x80 + 20, 224); // SizeOfOptionalHeader (PE32)
    size_t opt = 0x80 + 24;
    TestWriteLe16(pe.data() + opt, 0x010Bu);   // PE32 magic
    // Data Directory 2 (Resource): RVA = 0x2000, Size = 0x1000
    TestWriteLe32(pe.data() + opt + 96 + 16, 0x2000);
    TestWriteLe32(pe.data() + opt + 96 + 20, 0x1000);

    // Section 0 (.rsrc): VirtualSize = 0x1000, VirtualAddress = 0x2000, RawSize = 0x1000, RawPtr = 0x400
    size_t sec = opt + 224;
    std::memcpy(pe.data() + sec, ".rsrc", 5);
    TestWriteLe32(pe.data() + sec + 8, 0x1000);
    TestWriteLe32(pe.data() + sec + 12, 0x2000);
    TestWriteLe32(pe.data() + sec + 16, 0x1000);
    TestWriteLe32(pe.data() + sec + 20, 0x400);

    // Resource tree at file offset 0x400 (RVA 0x2000):
    // Root dir (0x00): 1 ID entry -> Type 3 (RT_ICON) -> subdir at 0x20
    size_t rr = 0x400;
    TestWriteLe16(pe.data() + rr + 14, 1);
    TestWriteLe32(pe.data() + rr + 16, 3);
    TestWriteLe32(pe.data() + rr + 20, 0x80000020u);
    // Name dir (0x20): 1 ID entry -> Name 1 -> subdir at 0x40
    TestWriteLe16(pe.data() + rr + 0x20 + 14, 1);
    TestWriteLe32(pe.data() + rr + 0x20 + 16, 1);
    TestWriteLe32(pe.data() + rr + 0x20 + 20, 0x80000040u);
    // Lang dir (0x40): 1 ID entry -> Lang 1033 -> data entry at 0x60
    TestWriteLe16(pe.data() + rr + 0x40 + 14, 1);
    TestWriteLe32(pe.data() + rr + 0x40 + 16, 1033);
    TestWriteLe32(pe.data() + rr + 0x40 + 20, 0x60);
    // Data entry (0x60): DataRVA = 0x2100 (file off 0x500), Size = dib_32x32.size()
    TestWriteLe32(pe.data() + rr + 0x60 + 0, 0x2100);
    TestWriteLe32(pe.data() + rr + 0x60 + 4, static_cast<uint32_t>(dib_32x32.size()));
    std::memcpy(pe.data() + 0x500, dib_32x32.data(), dib_32x32.size());

    const std::string pe_png = KioskHost::GetSessionDispatchImagePath() + ".pe.png";
    ASSERT_TRUE(ImageCrawler::ExtractPeNeIcon(pe.data(), pe.size(), pe_png));
    EXPECT_TRUE(VerifyPngHeaderAndDimensions(pe_png, 32, 32));
    KioskTestRemove(pe_png.c_str());
}

TEST(KioskCrawlerTest, ScanAndCatalogMachineDeduplicatesOnRescan) {
    KioskDatabase::GetInstance().Open(":memory:");
    const std::string hdd_path = KioskHost::GetSessionDispatchImagePath() + ".scan_mach.img";
    ASSERT_TRUE(WriteSyntheticFat16HddImage(hdd_path));

    MachineRecord mach;
    mach.id = "mach-phase6-scan";
    mach.display_name = "486DX2 Test Rig";
    mach.archetype_id = KioskArchetypes::DX2_486;
    mach.archetype_tier = 4;
    mach.boot_mode = BootMode::REAL_HDD_BOOT;
    mach.primary_hdd_path = hdd_path;
    ASSERT_TRUE(KioskDatabase::GetInstance().InsertMachine(mach));

    ImageCrawler::CrawlSummary sum1;
    ASSERT_TRUE(ImageCrawler::ScanAndCatalogMachine(KioskDatabase::GetInstance(), mach.id, "", sum1));
    EXPECT_EQ(sum1.total_discovered, 2);
    EXPECT_EQ(sum1.newly_inserted, 2);
    EXPECT_EQ(sum1.skipped_duplicates, 0);

    // Second scan must be idempotent (0 new inserts, 2 skipped duplicates)
    ImageCrawler::CrawlSummary sum2;
    ASSERT_TRUE(ImageCrawler::ScanAndCatalogMachine(KioskDatabase::GetInstance(), mach.id, "", sum2));
    EXPECT_EQ(sum2.total_discovered, 2);
    EXPECT_EQ(sum2.newly_inserted, 0);
    EXPECT_EQ(sum2.skipped_duplicates, 2);

    std::vector<CatalogItemRecord> items = KioskDatabase::GetInstance().GetItemsForMachine(mach.id);
    EXPECT_EQ(items.size(), 2U);

    KioskTestRemove(hdd_path.c_str());
    KioskDatabase::GetInstance().Close();
}

// Part 24 (§9.1): a GOG import into the HDD launches C:\GAMES\EYEOFTHE\START.EXE; the scan then
// picked EOB.EXE in the same folder and filed a second title, "Eyeofthe". An imported title
// owns its own folder: the scan adds nothing there (subfolders stay scannable).
TEST(KioskCrawlerTest, ScanLeavesAnImportedTitlesFolderToTheImport) {
    KioskDatabase::GetInstance().Open(":memory:");
    const std::string hdd_path = KioskHost::GetSessionDispatchImagePath() + ".scan_import_owner.img";
    ASSERT_TRUE(WriteSyntheticFat16HddImage(hdd_path));

    MachineRecord mach;
    mach.id = "mach-import-owner";
    mach.display_name = "Import Owner Rig";
    mach.archetype_id = KioskArchetypes::DX2_486;
    mach.archetype_tier = 4;
    mach.boot_mode = BootMode::REAL_HDD_BOOT;
    mach.primary_hdd_path = hdd_path;
    ASSERT_TRUE(KioskDatabase::GetInstance().InsertMachine(mach));

    // Learn what the scan finds, then start again with an import owning the first one's folder
    ImageCrawler::CrawlSummary probe;
    ASSERT_TRUE(ImageCrawler::ScanAndCatalogMachine(KioskDatabase::GetInstance(), mach.id, "", probe));
    std::vector<CatalogItemRecord> found = KioskDatabase::GetInstance().GetItemsForMachine(mach.id);
    ASSERT_EQ(2U, found.size());
    for (const auto& it : found) ASSERT_TRUE(KioskDatabase::GetInstance().DeleteCatalogItem(it.id));

    CatalogItemRecord imported;
    imported.id = "item-imported-owner";
    imported.machine_id = mach.id;
    imported.item_type = "GAME";
    imported.title = "Imported Game";
    imported.source_origin = "GOG_IMPORT";
    imported.launch_mechanism = LaunchMechanism::DOS_AUTOEXEC_INJECT;
    imported.guest_working_dir = found[0].guest_working_dir;
    imported.guest_executable = "START.EXE"; // Not the file the scan picks
    ASSERT_TRUE(KioskDatabase::GetInstance().InsertCatalogItem(imported));

    ImageCrawler::CrawlSummary sum;
    ASSERT_TRUE(ImageCrawler::ScanAndCatalogMachine(KioskDatabase::GetInstance(), mach.id, "", sum));
    EXPECT_EQ(2, sum.total_discovered);
    EXPECT_EQ(1, sum.skipped_duplicates);
    EXPECT_EQ(1, sum.newly_inserted);
    std::vector<CatalogItemRecord> items = KioskDatabase::GetInstance().GetItemsForMachine(mach.id);
    EXPECT_EQ(2U, items.size());
    for (const auto& it : items) {
        if (it.id != imported.id) EXPECT_NE(found[0].guest_working_dir, it.guest_working_dir);
    }

    KioskTestRemove(hdd_path.c_str());
    KioskDatabase::GetInstance().Close();
}

TEST(KioskDatabasePersistenceTest, DefaultPathAndMachinePersistsAcrossReopen) {
    const std::string def_path = KioskDatabase::GetDefaultDatabasePath();
    EXPECT_FALSE(def_path.empty());
    EXPECT_NE(def_path, ":memory:");
    EXPECT_NE(def_path.find("catalog.db"), std::string::npos);

    const std::string temp_db = KioskHost::GetSessionDispatchImagePath() + ".persist_test.db";
    KioskTestRemove(temp_db.c_str());
    KioskTestRemove((temp_db + "-wal").c_str());
    KioskTestRemove((temp_db + "-shm").c_str());
    // A backup beside a missing catalog would be restored (part 23): start from nothing
    KioskTestRemove(KioskDatabase::BackupPathFor(temp_db).c_str());

    ASSERT_TRUE(KioskDatabase::GetInstance().Open(temp_db));
    EXPECT_EQ(KioskDatabase::GetInstance().GetActiveDatabasePath(), temp_db);

    MachineRecord mach;
    mach.id = "mach-persist-01";
    mach.display_name = "Persistent 386DX";
    mach.archetype_id = KioskArchetypes::DX_386;
    mach.archetype_tier = 3;
    mach.boot_mode = BootMode::INTEGRATED_DOS;
    ASSERT_TRUE(KioskDatabase::GetInstance().InsertMachine(mach));
    KioskDatabase::GetInstance().Close();

    // Reopen from disk and confirm the machine survived restart
    ASSERT_TRUE(KioskDatabase::GetInstance().Open(temp_db));
    MachineRecord loaded;
    ASSERT_TRUE(KioskDatabase::GetInstance().GetMachine("mach-persist-01", loaded));
    EXPECT_EQ(loaded.display_name, "Persistent 386DX");
    EXPECT_EQ(loaded.archetype_id, KioskArchetypes::DX_386);
    KioskDatabase::GetInstance().Close();

    KioskTestRemove(temp_db.c_str());
    KioskTestRemove((temp_db + "-wal").c_str());
    KioskTestRemove((temp_db + "-shm").c_str());
    KioskTestRemove(KioskDatabase::BackupPathFor(temp_db).c_str()); // The second open backed it up
}

TEST(KioskCrawlerTest, Fat32ActiveFatAndSectorSizeGuard) {
    // 1. Non-512B sector size disk must be rejected before reading into 512B buffer
    imageDiskMemory non512_disk(10, 2, 8, 1024);
    FatReadOnlyVfs bad_vfs;
    EXPECT_FALSE(bad_vfs.OpenFromImageDisk(&non512_disk));

    // 2. FAT32 with BPB_ExtFlags = 0x0081 (mirroring disabled, FAT 1 active):
    // FAT 0 has stale EOC at cluster 3, while FAT 1 chains cluster 3 -> cluster 4.
    const std::string img_path = KioskHost::GetSessionDispatchImagePath() + ".fat32_active.img";
    const uint32_t part_lba = 32;
    const uint32_t rsvd_secs = 32;
    const uint32_t fat_secs = 8;
    const uint32_t data_lba = part_lba + rsvd_secs + (2 * fat_secs); // 80
    std::vector<uint8_t> img(160U * 512U, 0);

    img[510] = 0x55; img[511] = 0xAA;
    img[0x1BE + 0] = 0x80;
    img[0x1BE + 4] = 0x0C;
    TestWriteLe32(img.data() + 0x1BE + 8, part_lba);
    TestWriteLe32(img.data() + 0x1BE + 12, 70100);

    uint8_t* vbr = img.data() + part_lba * 512U;
    vbr[0] = 0xEB; vbr[1] = 0x58; vbr[2] = 0x90;
    TestWriteLe16(vbr + 11, 512);
    vbr[13] = 1;
    TestWriteLe16(vbr + 14, rsvd_secs);
    vbr[16] = 2; // 2 FATs
    TestWriteLe32(vbr + 32, 70100);
    TestWriteLe32(vbr + 36, fat_secs);
    TestWriteLe16(vbr + 40, 0x0081u); // Mirroring off, active FAT = 1
    TestWriteLe32(vbr + 44, 2);       // Root cluster = 2
    vbr[510] = 0x55; vbr[511] = 0xAA;

    // FAT 0: stale EOC on cluster 3
    uint8_t* fat0 = img.data() + (part_lba + rsvd_secs) * 512U;
    TestWriteLe32(fat0 + 2 * 4, 0x0FFFFFFFu);
    TestWriteLe32(fat0 + 3 * 4, 0x0FFFFFFFu);

    // FAT 1 (authoritative): cluster 3 -> cluster 4 -> EOC
    uint8_t* fat1 = img.data() + (part_lba + rsvd_secs + fat_secs) * 512U;
    TestWriteLe32(fat1 + 2 * 4, 0x0FFFFFFFu);
    TestWriteLe32(fat1 + 3 * 4, 4);
    TestWriteLe32(fat1 + 4 * 4, 0x0FFFFFFFu);

    uint8_t* root = img.data() + data_lba * 512U;
    TestWriteDirEntry83(root, "ACTIVE  TXT", 0x20, 3, 600);
    std::memset(img.data() + (data_lba + 1) * 512U, 'X', 512);
    std::memset(img.data() + (data_lba + 2) * 512U, 'Y', 512);

    std::FILE* f = KioskHost::OpenFile(img_path.c_str(), "wb");
    ASSERT_NE(f, nullptr);
    ASSERT_EQ(std::fwrite(img.data(), 1, img.size(), f), img.size());
    std::fclose(f);

    FatReadOnlyVfs vfs;
    ASSERT_TRUE(vfs.OpenImageFile(img_path));
    FatDirEntry active_entry;
    ASSERT_TRUE(vfs.FindPath("\\ACTIVE.TXT", active_entry));
    std::vector<uint8_t> data;
    ASSERT_TRUE(vfs.ReadFile(active_entry, data));
    ASSERT_EQ(data.size(), 600U);
    EXPECT_EQ(data[0], 'X');
    EXPECT_EQ(data[512], 'Y');

    vfs.Close();
    KioskTestRemove(img_path.c_str());
}

TEST(KioskCrawlerTest, Round2DriveGuardMbrBoundsAndTruncatedLeWindow) {
    // 1. FindPath must reject non-C: drive letters (e.g. D:\) against mounted C: volume
    const std::string hdd_path = KioskHost::GetSessionDispatchImagePath() + ".r2_drive.img";
    ASSERT_TRUE(WriteSyntheticFat16HddImage(hdd_path));
    FatReadOnlyVfs vfs;
    ASSERT_TRUE(vfs.OpenImageFile(hdd_path));
    FatDirEntry fe;
    EXPECT_TRUE(vfs.FindPath("C:\\DOOM2\\DOOM2.EXE", fe));
    EXPECT_FALSE(vfs.FindPath("D:\\DOOM2\\DOOM2.EXE", fe));
    vfs.Close();
    KioskTestRemove(hdd_path.c_str());

    // 2. Truncated LE payload window (size < true_file_size and < 4096 bytes available after LE) must return false
    std::vector<uint8_t> trunc_le(4096, 0x90);
    trunc_le[0] = 'M'; trunc_le[1] = 'Z';
    TestWriteLe32(trunc_le.data() + 0x3C, 3000);
    trunc_le[3000] = 'L'; trunc_le[3001] = 'E';
    ExecutableFingerprint fp;
    EXPECT_FALSE(SignatureMatcher::ComputeExecutableFingerprint(trunc_le.data(), trunc_le.size(), "BIG.EXE", fp, 10000));
    // Same buffer when true_file_size == buffer size (genuinely short LE) must succeed
    EXPECT_TRUE(SignatureMatcher::ComputeExecutableFingerprint(trunc_le.data(), trunc_le.size(), "SMALL.EXE", fp, 4096));
}

// ----------------------------------------------------------------------------
// Phase 7: GOG & Steam Ingestion Engine Tests
// ----------------------------------------------------------------------------

namespace {

struct TestZipFileSpec {
    std::string path;
    std::vector<uint8_t> data;
    bool deflate = false;
};

// Minimal in-memory PKZIP builder (Stored + Deflate via zlib) for Phase 7 tests
bool WriteSyntheticZipArchive(const std::string& zip_path, const std::vector<TestZipFileSpec>& files) {
    std::vector<uint8_t> out;
    struct CdRec {
        std::string path;
        uint16_t method;
        uint32_t crc;
        uint32_t csz;
        uint32_t usz;
        uint32_t lhoff;
    };
    std::vector<CdRec> cds;

    auto push16 = [&](uint16_t v) {
        out.push_back(static_cast<uint8_t>(v & 0xFF));
        out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    };
    auto push32 = [&](uint32_t v) {
        out.push_back(static_cast<uint8_t>(v & 0xFF));
        out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
        out.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
        out.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
    };

    for (size_t i = 0; i < files.size(); ++i) {
        const TestZipFileSpec& f = files[i];
        uint32_t crc = SignatureMatcher::ComputeCrc32(f.data.data(), f.data.size());
        std::vector<uint8_t> payload = f.data;
        uint16_t method = 0;

        if (f.deflate && !f.data.empty()) {
            z_stream zs;
            std::memset(&zs, 0, sizeof(zs));
            if (deflateInit2(&zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK) {
                return false;
            }
            payload.resize(deflateBound(&zs, static_cast<uLong>(f.data.size())));
            zs.next_in = const_cast<Bytef*>(f.data.data());
            zs.avail_in = static_cast<uInt>(f.data.size());
            zs.next_out = payload.data();
            zs.avail_out = static_cast<uInt>(payload.size());
            int zrc = deflate(&zs, Z_FINISH);
            deflateEnd(&zs);
            if (zrc != Z_STREAM_END) return false;
            payload.resize(zs.total_out);
            method = 8;
        }

        uint32_t lhoff = static_cast<uint32_t>(out.size());
        push32(0x04034b50U);
        push16(20);
        push16(0);
        push16(method);
        push16(0);
        push16(0);
        push32(crc);
        push32(static_cast<uint32_t>(payload.size()));
        push32(static_cast<uint32_t>(f.data.size()));
        push16(static_cast<uint16_t>(f.path.size()));
        push16(0);
        out.insert(out.end(), f.path.begin(), f.path.end());
        out.insert(out.end(), payload.begin(), payload.end());

        CdRec cd;
        cd.path = f.path;
        cd.method = method;
        cd.crc = crc;
        cd.csz = static_cast<uint32_t>(payload.size());
        cd.usz = static_cast<uint32_t>(f.data.size());
        cd.lhoff = lhoff;
        cds.push_back(cd);
    }

    uint32_t cd_off = static_cast<uint32_t>(out.size());
    for (size_t i = 0; i < cds.size(); ++i) {
        const CdRec& cd = cds[i];
        push32(0x02014b50U);
        push16(20);
        push16(20);
        push16(0);
        push16(cd.method);
        push16(0);
        push16(0);
        push32(cd.crc);
        push32(cd.csz);
        push32(cd.usz);
        push16(static_cast<uint16_t>(cd.path.size()));
        push16(0);
        push16(0);
        push16(0);
        push16(0);
        push32(0);
        push32(cd.lhoff);
        out.insert(out.end(), cd.path.begin(), cd.path.end());
    }
    uint32_t cd_size = static_cast<uint32_t>(out.size()) - cd_off;

    push32(0x06054b50U);
    push16(0);
    push16(0);
    push16(static_cast<uint16_t>(cds.size()));
    push16(static_cast<uint16_t>(cds.size()));
    push32(cd_size);
    push32(cd_off);
    push16(0);

    KioskTestOfstream ofs(zip_path.c_str(), std::ios::out | std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) return false;
    ofs.write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()));
    return ofs.good();
}

std::vector<uint8_t> StrToBytes(const std::string& s) {
    return std::vector<uint8_t>(s.begin(), s.end());
}

std::vector<uint8_t> BuildSyntheticIso9660Bytes(const std::string& volume_label) {
    std::vector<uint8_t> iso(0x8800, 0);
    iso[0x8000] = 0x01;
    std::memcpy(iso.data() + 0x8001, "CD001", 5);
    std::memset(iso.data() + 0x8028, ' ', 32);
    size_t n = (std::min)(volume_label.size(), static_cast<size_t>(32));
    std::memcpy(iso.data() + 0x8028, volume_label.data(), n);
    return iso;
}

} // anonymous namespace

TEST(KioskPhase7Test, ConfTranslatorArchetypeScoringAndSecondaryFilter) {
    EXPECT_TRUE(ConfTranslator::IsSecondaryProfileConf("dosbox_doom_settings.conf"));
    EXPECT_TRUE(ConfTranslator::IsSecondaryProfileConf("dosbox_doom_server.conf"));
    EXPECT_FALSE(ConfTranslator::IsSecondaryProfileConf("dosbox_doom.conf"));
    EXPECT_FALSE(ConfTranslator::IsSecondaryProfileConf("dosbox_doom_single.conf"));

    std::string delta;

    // 1. XT 8088 (CGA / cycles < 600)
    ConfTranslationResult r_xt;
    ConfTranslator::ParseConfString("[dosbox]\nmachine=cga\n[cpu]\ncycles=fixed 300\n", ".", r_xt);
    EXPECT_EQ(ConfTranslator::ScoreArchetype(r_xt, false, false, delta), KioskArchetypes::XT_8088);

    // 2. AT 286 (EGA / cycles 1500)
    ConfTranslationResult r_286;
    ConfTranslator::ParseConfString("[dosbox]\nmachine=ega\n[cpu]\ncycles=fixed 1500\n", ".", r_286);
    EXPECT_EQ(ConfTranslator::ScoreArchetype(r_286, false, false, delta), KioskArchetypes::AT_286);

    // 3. 386DX (SVGA / cycles 8000)
    ConfTranslationResult r_386;
    ConfTranslator::ParseConfString("[dosbox]\nmachine=svga_s3\n[cpu]\ncycles=fixed 8000\n[sblaster]\nsbtype=sbpro2\n", ".", r_386);
    EXPECT_EQ(ConfTranslator::ScoreArchetype(r_386, false, false, delta), KioskArchetypes::DX_386);

    // 4. 486DX2 (cycles > 40000 -> emits cycles=max override)
    ConfTranslationResult r_486;
    ConfTranslator::ParseConfString("[cpu]\ncycles=fixed 50000\n", ".", r_486);
    EXPECT_EQ(ConfTranslator::ScoreArchetype(r_486, false, false, delta), KioskArchetypes::DX2_486);
    EXPECT_NE(delta.find("cycles = max"), std::string::npos);

    // 5. Pentium 3dfx (glide=true or Win9x PE)
    ConfTranslationResult r_p5;
    ConfTranslator::ParseConfString("[glide]\nglide=true\n", ".", r_p5);
    EXPECT_EQ(ConfTranslator::ScoreArchetype(r_p5, false, false, delta), KioskArchetypes::PENTIUM_3DFX);
    EXPECT_EQ(ConfTranslator::ScoreArchetype(r_386, true, false, delta), KioskArchetypes::PENTIUM_3DFX);
}

TEST(KioskPhase7Test, ConfTranslatorAutoexecAst) {
    const std::string base_conf =
        "[dosbox]\nmemsize=16\n"
        "[cpu]\ncycles=max\n";
    const std::string single_conf =
        "[autoexec]\n"
        "# GOG launch script\n"
        "@echo off\n"
        "mount C \"..\"\n"
        "mount C \"..\\cloud_saves\" -t overlay\n"
        "imgmount d \"..\\cd1.inst\" \"..\\cd2.inst\" -t iso -fs iso\n"
        "c:\n"
        "cd tomb\n"
        "dos4gw.exe tomb.exe -nojoy\n"
        "exit\n";

    ConfTranslationResult res;
    ASSERT_TRUE(ConfTranslator::ParseConfString(base_conf, "/sandbox/__support/app", res));
    ASSERT_TRUE(ConfTranslator::ParseConfString(single_conf, "/sandbox/__support/app", res));

    EXPECT_EQ(res.resolved_game_root, "/sandbox/__support");
    ASSERT_EQ(res.overlay_dirs.size(), 1U);
    EXPECT_EQ(res.overlay_dirs[0], "/sandbox/__support/cloud_saves");
    ASSERT_EQ(res.media_mounts.size(), 1U);
    EXPECT_EQ(res.media_mounts[0].drive_letter, 'D');
    EXPECT_TRUE(res.media_mounts[0].is_imgmount);
    ASSERT_EQ(res.media_mounts[0].raw_paths.size(), 2U);
    EXPECT_EQ(res.media_mounts[0].raw_paths[0], "..\\cd1.inst");
    EXPECT_EQ(res.media_mounts[0].raw_paths[1], "..\\cd2.inst");

    EXPECT_EQ(res.guest_working_dir, "C:\\TOMB");
    EXPECT_EQ(res.guest_executable, "DOS4GW.EXE");
    EXPECT_EQ(res.guest_arguments, "tomb.exe -nojoy");
}

TEST(KioskPhase7Test, CueSanitizerAndIsoNormalizer) {
    const std::string base_tmp = KioskHost::GetSessionDispatchImagePath() + ".p7_cue";
    const std::string src_dir = base_tmp + "_src";
    const std::string pool_dir = base_tmp + "_pool";
    KioskTestRemove((pool_dir + "/homm2_cd1.cue").c_str());
    KioskTestRemove((pool_dir + "/homm2_cd1.bin").c_str());
    KioskTestRemove((pool_dir + "/homm2_cd2.iso").c_str());
    // A previous run's audio dir marks the homm2_cd1 stem as taken: clear it as well
    KioskTestRemove((pool_dir + "/homm2_cd1_audio/track02.ogg").c_str());
#if defined(_WIN32)
    KioskTestRmdir(pool_dir + "/homm2_cd1_audio");
#else
    rmdir((pool_dir + "/homm2_cd1_audio").c_str());
#endif

    // Create mock .inst + .gog + audio track
    std::vector<TestZipFileSpec> specs;
    specs.push_back({"GAME.GOG", BuildSyntheticIso9660Bytes("HOMM2_CD1"), false});
    specs.push_back({"GAME.INST", StrToBytes(
        "FILE \"GAME.GOG\" BINARY\n"
        "  TRACK 01 MODE1/2048\n"
        "    INDEX 01 00:00:00\n"
        "FILE \"MUSIC\\TRACK02.OGG\" MP3\n"
        "  TRACK 02 AUDIO\n"
        "    INDEX 01 00:00:00\n"), false});
    specs.push_back({"MUSIC/TRACK02.OGG", StrToBytes("OggS_mock_audio_data"), false});
    specs.push_back({"STANDALONE.GOG", BuildSyntheticIso9660Bytes("STANDALONE_DISC"), false});

    const std::string zip_path = base_tmp + ".zip";
    ASSERT_TRUE(WriteSyntheticZipArchive(zip_path, specs));
    std::string err;
    ASSERT_TRUE(ArchiveImporter::ExtractZipArchive(zip_path, src_dir, err)) << err;

    std::vector<NormalizedMediaEntry> entries;
    ASSERT_TRUE(ArchiveImporter::NormalizeMediaInSandbox(src_dir, "homm2", pool_dir, entries, err)) << err;
    ASSERT_EQ(entries.size(), 2U);

    // Entry 0: CUE+BIN with Redbook audio
    EXPECT_EQ(entries[0].media_type, "CDROM_CUE");
    EXPECT_TRUE(entries[0].has_redbook_audio);
    EXPECT_EQ(entries[0].volume_label, "HOMM2_CD1");

    // Verify rewritten CUE sheet uses lowercase relative POSIX paths
    KioskTestIfstream cf(entries[0].normalized_pool_path.c_str());
    ASSERT_TRUE(cf.is_open());
    std::stringstream cbuf;
    cbuf << cf.rdbuf();
    std::string cue_out = cbuf.str();
    EXPECT_NE(cue_out.find("FILE \"homm2_cd1.bin\" BINARY"), std::string::npos);
    EXPECT_NE(cue_out.find("FILE \"homm2_cd1_audio/track02.ogg\" MP3"), std::string::npos);

    // Entry 1: Standalone .gog -> .iso
    EXPECT_EQ(entries[1].media_type, "CDROM_ISO");
    EXPECT_FALSE(entries[1].has_redbook_audio);
    EXPECT_EQ(entries[1].volume_label, "STANDALONE_DISC");

    KioskTestRemove(zip_path.c_str());
}

TEST(KioskPhase7Test, ZipExtractorDeflateZipSlipAndSteamBackupGuard) {
    const std::string base_tmp = KioskHost::GetSessionDispatchImagePath() + ".p7_zip";

    // 1. Valid Deflate + Stored Steam zip with redundant SteamApps/common/MyGame/ wrapper
    const std::string good_zip = base_tmp + "_good.zip";
    const std::string expected_exe = "MZ_FAKE_DOS_BINARY_PAYLOAD_1234567890";
    const std::string expected_appid = "2310\n";
    std::vector<TestZipFileSpec> good_specs;
    good_specs.push_back({"SteamApps\\common\\MyGame\\GAME.EXE", StrToBytes(expected_exe), true});
    good_specs.push_back({"SteamApps\\common\\MyGame\\steam_appid.txt", StrToBytes(expected_appid), false});
    ASSERT_TRUE(WriteSyntheticZipArchive(good_zip, good_specs));

    std::string err;
    const std::string out_dir = base_tmp + "_out_v2";
    KioskTestRemove((out_dir + "/GAME.EXE").c_str());
    KioskTestRemove((out_dir + "/steam_appid.txt").c_str());
    ASSERT_TRUE(ArchiveImporter::ExtractZipArchive(good_zip, out_dir, err)) << err;
    {
        KioskTestIfstream f((out_dir + "/GAME.EXE").c_str(), std::ios::binary);
        ASSERT_TRUE(f.is_open());
        std::string actual((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        EXPECT_EQ(actual, expected_exe);
    }
    {
        KioskTestIfstream f((out_dir + "/steam_appid.txt").c_str(), std::ios::binary);
        ASSERT_TRUE(f.is_open());
        std::string actual((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        EXPECT_EQ(actual, expected_appid);
    }
    KioskTestRemove((out_dir + "/GAME.EXE").c_str());
    KioskTestRemove((out_dir + "/steam_appid.txt").c_str());

    // 2. Zip-Slip rejection (both standard ".." and Win32-normalized ".. " trailing space)
    const std::string slip_zip = base_tmp + "_slip.zip";
    std::vector<TestZipFileSpec> slip_specs;
    slip_specs.push_back({"../../evil.txt", StrToBytes("pwned"), false});
    ASSERT_TRUE(WriteSyntheticZipArchive(slip_zip, slip_specs));
    EXPECT_FALSE(ArchiveImporter::ExtractZipArchive(slip_zip, out_dir + "_slip", err));
    EXPECT_NE(err.find("Zip-Slip"), std::string::npos);

    const std::string win_slip_zip = base_tmp + "_winslip.zip";
    std::vector<TestZipFileSpec> win_slip_specs;
    win_slip_specs.push_back({".. /evil.txt", StrToBytes("pwned"), false});
    ASSERT_TRUE(WriteSyntheticZipArchive(win_slip_zip, win_slip_specs));
    EXPECT_FALSE(ArchiveImporter::ExtractZipArchive(win_slip_zip, out_dir + "_winslip", err));
    EXPECT_NE(err.find("Zip-Slip"), std::string::npos);
    KioskTestRemove(win_slip_zip.c_str());

    // 3. Steam encrypted backup (.csd + sku.sis) detection
    const std::string csd_zip = base_tmp + "_csd.zip";
    std::vector<TestZipFileSpec> csd_specs;
    csd_specs.push_back({"Indy/sku.sis", StrToBytes("\"sku\" {}"), false});
    csd_specs.push_back({"Indy/6011_depotcache_1.csd", StrToBytes("encrypted"), false});
    ASSERT_TRUE(WriteSyntheticZipArchive(csd_zip, csd_specs));
    EXPECT_FALSE(ArchiveImporter::ExtractZipArchive(csd_zip, out_dir + "_csd", err));
    EXPECT_NE(err.find("encrypted backup"), std::string::npos);

    KioskTestRemove(good_zip.c_str());
    KioskTestRemove(slip_zip.c_str());
    KioskTestRemove(csd_zip.c_str());
}

TEST(KioskPhase7Test, GogMetadataJsonIcoAndCruftSanitizer) {
    const std::string gog_json =
        "{\n"
        "  \"gameId\": \"1432575012\",\n"
        "  \"name\": \"Eye of the Beholder\",\n"
        "  \"developer\": \"Westwood Associates\",\n"
        "  \"releaseDate\": \"1991-01-01\",\n"
        "  \"playTasks\": [\n"
        "    { \"category\": \"tool\", \"path\": \"DOSBOX\\\\GOGDOSConfig.exe\" },\n"
        "    { \"category\": \"game\", \"isPrimary\": true, \"path\": \"DOSBOX\\\\DOSBox.exe\", \"arguments\": \"-conf dosbox_eob1.conf\" }\n"
        "  ]\n"
        "}";
    IngestMetadata meta;
    ASSERT_TRUE(ArchiveImporter::ParseGogInfoJson(gog_json, meta));
    EXPECT_EQ(meta.title, "Eye of the Beholder");
    EXPECT_EQ(meta.gog_game_id, "1432575012");
    EXPECT_EQ(meta.developer, "Westwood Associates");
    EXPECT_EQ(meta.release_year, 1991);
    EXPECT_EQ(meta.source_origin, "GOG_IMPORT");
    EXPECT_EQ(meta.primary_play_task_path, "DOSBOX\\DOSBox.exe");

    // Verify Inno Setup PE marker detection
    const std::string fake_inno = KioskHost::GetSessionDispatchImagePath() + ".p7_inno.exe";
    {
        KioskTestOfstream f(fake_inno.c_str(), std::ios::binary | std::ios::trunc);
        f << "MZ" << std::string(128, '\0') << "Inno Setup Setup Data (5.6.2)";
    }
    EXPECT_EQ(ArchiveImporter::DetectSourceFormat(fake_inno), IngestSourceFormat::GOG_INNOSETUP);
    KioskTestRemove(fake_inno.c_str());
}

// ----------------------------------------------------------------------------
// Subprocess runner (Phase 9 part 11): output, start failure, timeout, cancel and inheritance.
// The children are system programs; a shell is only the test's way to script one, the runner
// itself never uses a shell.
// ----------------------------------------------------------------------------
struct KioskTestCommand {
    std::string exe;
    std::vector<std::string> args;
};

#if defined(_WIN32)
static std::string KioskTestSystemExe(const char* name) {
    char dir[MAX_PATH];
    const UINT n = GetSystemDirectoryA(dir, MAX_PATH);
    return std::string(dir, n) + "\\" + name;
}
#endif

static KioskTestCommand KioskTestShell(const std::string& line) {
#if defined(_WIN32)
    return {KioskTestSystemExe("cmd.exe"), {"/d", "/c", line}};
#else
    return {"/bin/sh", {"-c", line}};
#endif
}

// Runs for about 30 s unless killed
static KioskTestCommand KioskTestLongChild() {
#if defined(_WIN32)
    return {KioskTestSystemExe("PING.EXE"), {"-n", "30", "127.0.0.1"}};
#else
    return {"/bin/sh", {"-c", "exec sleep 30"}};
#endif
}

static long long KioskTestMsSince(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
}

TEST(KioskProcessRunnerTest, CapturesOutputAndExitCode) {
#if defined(_WIN32)
    const KioskTestCommand c = KioskTestShell("echo hello& exit 3");
#else
    const KioskTestCommand c = KioskTestShell("echo hello; exit 3");
#endif
    const kiosk_import::ProcessResult r = kiosk_import::RunProcessCaptured(c.exe, c.args);
    EXPECT_EQ(r.status, kiosk_import::ProcessStatus::EXITED);
    EXPECT_EQ(r.exit_code, 3);
    EXPECT_NE(r.output.find("hello"), std::string::npos) << r.output;

    // Output past the cap is read and dropped; the child still runs to its exit
    kiosk_import::ProcessOptions capped;
    capped.max_output = 4;
    const kiosk_import::ProcessResult r2 = kiosk_import::RunProcessCaptured(c.exe, c.args, capped);
    EXPECT_EQ(r2.status, kiosk_import::ProcessStatus::EXITED);
    EXPECT_EQ(r2.exit_code, 3);
    EXPECT_EQ(r2.output, "hell");
}

TEST(KioskProcessRunnerTest, MissingProgramFailsToStart) {
    const std::string missing = KioskHost::GetSessionDispatchImagePath() + ".no_such_program.exe";
    const kiosk_import::ProcessResult r = kiosk_import::RunProcessCaptured(missing, {"--info"});
    EXPECT_EQ(r.status, kiosk_import::ProcessStatus::START_FAILED);
    EXPECT_NE(r.output.find(missing), std::string::npos) << r.output;
}

TEST(KioskProcessRunnerTest, TimeoutKillsTheChild) {
    const KioskTestCommand c = KioskTestLongChild();
    kiosk_import::ProcessOptions opts;
    opts.timeout_ms = 300;
    const auto t0 = std::chrono::steady_clock::now();
    const kiosk_import::ProcessResult r = kiosk_import::RunProcessCaptured(c.exe, c.args, opts);
    EXPECT_EQ(r.status, kiosk_import::ProcessStatus::TIMED_OUT);
    EXPECT_LT(KioskTestMsSince(t0), 10000); // Not the child's 30 s
}

TEST(KioskProcessRunnerTest, CancelStopsTheChild) {
    const KioskTestCommand c = KioskTestLongChild();
    const auto t0 = std::chrono::steady_clock::now();
    kiosk_import::ProcessOptions opts;
    opts.should_cancel = [t0]() { return KioskTestMsSince(t0) >= 300; };
    const kiosk_import::ProcessResult r = kiosk_import::RunProcessCaptured(c.exe, c.args, opts);
    EXPECT_EQ(r.status, kiosk_import::ProcessStatus::CANCELLED);
    EXPECT_LT(KioskTestMsSince(t0), 10000);

    // Already cancelled: nothing is started (a missing program is not even looked up)
    kiosk_import::ProcessOptions early;
    early.should_cancel = []() { return true; };
    const std::string missing = KioskHost::GetSessionDispatchImagePath() + ".no_such_program.exe";
    EXPECT_EQ(kiosk_import::RunProcessCaptured(missing, {}, early).status, kiosk_import::ProcessStatus::CANCELLED);

    // A throwing token counts as a cancel, so the child is never left running
    kiosk_import::ProcessOptions throwing;
    int calls = 0;
    throwing.should_cancel = [&calls]() -> bool {
        if (++calls > 1) throw std::runtime_error("token failed");
        return false;
    };
    EXPECT_EQ(kiosk_import::RunProcessCaptured(c.exe, c.args, throwing).status, kiosk_import::ProcessStatus::CANCELLED);
}

// A process the child starts can hold the output pipe after the child exits; the run still ends
// when the child does (and the job or process group kills the straggler)
TEST(KioskProcessRunnerTest, GrandchildHoldingThePipeDoesNotStallTheRun) {
#if defined(_WIN32)
    const KioskTestCommand c = KioskTestShell("start /b " + KioskTestSystemExe("PING.EXE") + " -n 30 127.0.0.1& echo x");
#else
    const KioskTestCommand c = KioskTestShell("sleep 30 & echo x");
#endif
    const auto t0 = std::chrono::steady_clock::now();
    const kiosk_import::ProcessResult r = kiosk_import::RunProcessCaptured(c.exe, c.args);
    EXPECT_EQ(r.status, kiosk_import::ProcessStatus::EXITED);
    EXPECT_EQ(r.exit_code, 0);
    EXPECT_NE(r.output.find("x"), std::string::npos) << r.output;
    EXPECT_LT(KioskTestMsSince(t0), 10000); // Not the grandchild's 30 s
}

// The child gets its output pipe and the null input only. Here the test holds the only other
// write end of an inheritable pipe; once the child runs it closes it, and the pipe must break
// at once. A child that inherited the write end keeps it open until it exits.
TEST(KioskProcessRunnerTest, ChildInheritsNoOtherHandles) {
    const KioskTestCommand c = KioskTestLongChild();
    bool pipe_broke = false;
    int calls = 0;
    kiosk_import::ProcessOptions opts;
#if defined(_WIN32)
    SECURITY_ATTRIBUTES sa;
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = nullptr;
    sa.bInheritHandle = TRUE;
    HANDLE read_end = nullptr;
    HANDLE write_end = nullptr;
    ASSERT_TRUE(CreatePipe(&read_end, &write_end, &sa, 0));
    SetHandleInformation(read_end, HANDLE_FLAG_INHERIT, 0);
    opts.should_cancel = [&]() {
        if (++calls == 1) return false; // The check before the start: the child is not running yet
        if (write_end) {
            CloseHandle(write_end);
            write_end = nullptr;
        }
        DWORD avail = 0;
        if (!PeekNamedPipe(read_end, nullptr, 0, nullptr, &avail, nullptr) &&
            GetLastError() == ERROR_BROKEN_PIPE) {
            pipe_broke = true;
            return true;
        }
        return calls > 40; // ~2 s: the child holds the write end
    };
    const kiosk_import::ProcessResult r = kiosk_import::RunProcessCaptured(c.exe, c.args, opts);
    if (write_end) CloseHandle(write_end);
    CloseHandle(read_end);
#else
    int fds[2];
    ASSERT_EQ(pipe(fds), 0); // Not close-on-exec: inheritable
    int write_end = fds[1];
    opts.should_cancel = [&]() {
        if (++calls == 1) return false; // The check before the start: the child is not running yet
        if (write_end >= 0) {
            close(write_end);
            write_end = -1;
        }
        struct pollfd pfd;
        pfd.fd = fds[0];
        pfd.events = POLLIN;
        pfd.revents = 0;
        char byte = 0;
        if (poll(&pfd, 1, 0) > 0 && read(fds[0], &byte, 1) == 0) {
            pipe_broke = true;
            return true;
        }
        return calls > 40;
    };
    const kiosk_import::ProcessResult r = kiosk_import::RunProcessCaptured(c.exe, c.args, opts);
    if (write_end >= 0) close(write_end);
    close(fds[0]);
#endif
    EXPECT_EQ(r.status, kiosk_import::ProcessStatus::CANCELLED);
    EXPECT_TRUE(pipe_broke) << "the child inherited a handle it was not given";
}

// A cancelled innoextract fails the import cleanly: no staging left behind, nothing catalogued
TEST_F(KioskDatabaseFixture, CancelledGogImportLeavesNothingBehind) {
    const std::string base_tmp = KioskHost::GetSessionDispatchImagePath() + ".p9_cancel";
    const std::string installer = base_tmp + "_setup.exe";
    const std::string data_root = base_tmp + "_root";
    struct Cleanup {
        std::string installer;
        std::string root;
        ~Cleanup() {
            KioskTestRemove(installer.c_str());
            kiosk_import::RemoveTreeRecursive(root);
        }
    } cleanup{installer, data_root};
    {
        KioskTestOfstream f(installer.c_str(), std::ios::binary | std::ios::trunc);
        f << "MZ" << std::string(128, '\0') << "Inno Setup Setup Data (5.6.2)";
    }
    IngestOptions opts;
    opts.source_path = installer;
    opts.kiosk_data_root = data_root;
    opts.innoextract_binary = KioskTestLongChild().exe; // Any program: it is never started
    opts.should_cancel = []() { return true; };
    const IngestResult res = ArchiveImporter::ImportArchive(KioskDatabase::GetInstance(), opts);
    EXPECT_FALSE(res.success);
    EXPECT_NE(res.error_message.find("cancelled"), std::string::npos) << res.error_message;
    std::vector<kiosk_import::FsDirEntry> staged;
    kiosk_import::ListDirEntries(data_root + "/ingest_staging", staged);
    EXPECT_TRUE(staged.empty());
    EXPECT_TRUE(KioskDatabase::GetInstance().GetAllCatalogItems().empty());
}

// ----------------------------------------------------------------------------
// Import hardening (PR #11 review): JSON scoping, ZIP wrapper/limits, ICO frames, CUE parsing,
// media_pool cleanup and name exhaustion
// ----------------------------------------------------------------------------

namespace {

bool HdFileExists(const std::string& path) {
    KioskTestIfstream f(path.c_str(), std::ios::binary);
    return f.is_open();
}

std::string HdReadFile(const std::string& path) {
    KioskTestIfstream f(path.c_str(), std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

bool HdWriteFile(const std::string& path, const std::string& data) {
    KioskTestOfstream f(path.c_str(), std::ios::binary | std::ios::trunc);
    if (!f.is_open()) return false;
    f << data;
    return f.good();
}

} // anonymous namespace

TEST(KioskImportHardeningTest, GogMetadataUsesRootFieldsAndStringAwarePlayTasks) {
    // A nested "name" precedes the root one, and task arguments contain ']' and '}'
    const std::string gog_json =
        "\xEF\xBB\xBF{\n"
        "  \"dependencies\": { \"name\": \"DOSBox runtime\" },\n"
        "  \"name\": \"Indiana Jones\",\n"
        "  \"gameId\": \"1207666283\",\n"
        "  \"playTasks\": [\n"
        "    { \"category\": \"game\", \"name\": \"Fallback\", \"path\": \"FALLBACK.EXE\" },\n"
        "    { \"category\": \"game\", \"isPrimary\": true, \"path\": \"ATLANTIS.EXE\",\n"
        "      \"arguments\": \"-label \\\"[demo]\\\" -cfg {x}\" }\n"
        "  ]\n"
        "}";
    IngestMetadata meta;
    ASSERT_TRUE(ArchiveImporter::ParseGogInfoJson(gog_json, meta));
    EXPECT_EQ(meta.title, "Indiana Jones");
    EXPECT_EQ(meta.gog_game_id, "1207666283");
    EXPECT_EQ(meta.primary_play_task_path, "ATLANTIS.EXE");
    EXPECT_EQ(meta.primary_play_task_args, "-label \"[demo]\" -cfg {x}");

    // A name that exists only inside a nested object is not the game's title
    IngestMetadata nested_only;
    EXPECT_FALSE(ArchiveImporter::ParseGogInfoJson("{\"support\": {\"name\": \"Not The Game\"}}", nested_only));
    EXPECT_TRUE(nested_only.title.empty());

    // Without a primary task, the first "game" task is still the fallback
    IngestMetadata fallback;
    ASSERT_TRUE(ArchiveImporter::ParseGogInfoJson(
        "{\"name\":\"X\",\"playTasks\":[{\"category\":\"tool\",\"path\":\"SETUP.EXE\"},"
        "{\"category\":\"game\",\"path\":\"GAME.EXE\",\"arguments\":\"]\"}]}", fallback));
    EXPECT_EQ(fallback.primary_play_task_path, "GAME.EXE");
    EXPECT_EQ(fallback.primary_play_task_args, "]");
}

TEST(KioskImportHardeningTest, ZipWrapperStripRequiresSameCaseComponent) {
    const std::string base_tmp = KioskHost::GetSessionDispatchImagePath() + ".hd_zipcase";
    const std::string zip_path = base_tmp + ".zip";
    const std::string out_dir = base_tmp + "_out";
    std::vector<TestZipFileSpec> specs;
    specs.push_back({"Pack/RUN.EXE", StrToBytes("MZ_RUN"), false});
    specs.push_back({"pack/DATA.TXT", StrToBytes("data"), false});
    ASSERT_TRUE(WriteSyntheticZipArchive(zip_path, specs));

    std::string err;
    ASSERT_TRUE(ArchiveImporter::ExtractZipArchive(zip_path, out_dir, err)) << err;
    // "Pack" and "pack" are different directories on a case-sensitive host: nothing is stripped
    EXPECT_FALSE(HdFileExists(out_dir + "/RUN.EXE"));
    EXPECT_TRUE(HdFileExists(out_dir + "/Pack/RUN.EXE"));
    EXPECT_TRUE(HdFileExists(out_dir + "/pack/DATA.TXT"));

    KioskTestRemove((out_dir + "/Pack/RUN.EXE").c_str());
    KioskTestRemove((out_dir + "/pack/DATA.TXT").c_str());
    KioskTestRemove(zip_path.c_str());
}

TEST(KioskImportHardeningTest, ZipRejectsOversizedCentralDirectoryBeforeAllocating) {
    const std::string zip_path = KioskHost::GetSessionDispatchImagePath() + ".hd_zipcd.zip";
    const uint32_t cd_size = 64U * 1024U * 1024U + 1U;
    {
        KioskTestOfstream f(zip_path.c_str(), std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(f.is_open());
        f.seekp(static_cast<std::streamoff>(cd_size)); // Sparse where supported: no 64 MiB write
        const uint8_t eocd[22] = {
            0x50, 0x4B, 0x05, 0x06, 0, 0, 0, 0, 1, 0, 1, 0,
            static_cast<uint8_t>(cd_size), static_cast<uint8_t>(cd_size >> 8),
            static_cast<uint8_t>(cd_size >> 16), static_cast<uint8_t>(cd_size >> 24),
            0, 0, 0, 0, 0, 0};
        f.write(reinterpret_cast<const char*>(eocd), sizeof(eocd));
        ASSERT_TRUE(f.good());
    }
    std::string err;
    EXPECT_FALSE(ArchiveImporter::ExtractZipArchive(zip_path, zip_path + "_out", err));
    EXPECT_NE(err.find("metadata size limit"), std::string::npos) << err;
    KioskTestRemove(zip_path.c_str());
}

TEST(KioskImportHardeningTest, ZipReportsDirectoryEntryThatCannotBeCreated) {
    const std::string base_tmp = KioskHost::GetSessionDispatchImagePath() + ".hd_zipdir";
    const std::string zip_path = base_tmp + ".zip";
    const std::string out_dir = base_tmp + "_out";
    KioskTestRemove((out_dir + "/blocker").c_str());
    std::vector<TestZipFileSpec> specs;
    specs.push_back({"blocker", StrToBytes("a file where a directory is expected"), false});
    specs.push_back({"blocker/sub/", std::vector<uint8_t>(), false});
    ASSERT_TRUE(WriteSyntheticZipArchive(zip_path, specs));

    std::string err;
    EXPECT_FALSE(ArchiveImporter::ExtractZipArchive(zip_path, out_dir, err));
    EXPECT_NE(err.find("Failed to create extracted directory"), std::string::npos) << err;
    KioskTestRemove((out_dir + "/blocker").c_str());
    KioskTestRemove(zip_path.c_str());
}

TEST(KioskImportHardeningTest, PngStreamMustDecodeToTheIhdrSize) {
    auto be32 = [](uint32_t v) {
        std::string s(4, '\0');
        s[0] = static_cast<char>(v >> 24); s[1] = static_cast<char>(v >> 16);
        s[2] = static_cast<char>(v >> 8);  s[3] = static_cast<char>(v);
        return s;
    };
    auto chunk = [&](const char* type, const std::string& body) {
        std::string tb = std::string(type, 4) + body;
        const uLong crc = crc32(crc32(0L, Z_NULL, 0), reinterpret_cast<const Bytef*>(tb.data()), static_cast<uInt>(tb.size()));
        return be32(static_cast<uint32_t>(body.size())) + tb + be32(static_cast<uint32_t>(crc));
    };
    auto zip = [](const std::string& raw) {
        uLongf out_len = compressBound(static_cast<uLong>(raw.size()));
        std::string out(out_len, '\0');
        EXPECT_EQ(compress(reinterpret_cast<Bytef*>(&out[0]), &out_len, reinterpret_cast<const Bytef*>(raw.data()),
                           static_cast<uLong>(raw.size())), Z_OK);
        out.resize(out_len);
        return out;
    };
    auto check = [](const std::string& png, size_t* stream_size = nullptr) {
        return ArchiveImporter::IsCompletePngStream(reinterpret_cast<const uint8_t*>(png.data()), png.size(), stream_size);
    };
    const std::string sig("\x89PNG\r\n\x1A\n", 8);
    // 2x2 RGBA8, non-interlaced: 2 scanlines of (filter byte + 8 bytes)
    const std::string ihdr = chunk("IHDR", be32(2) + be32(2) + std::string("\x08\x06\x00\x00\x00", 5));
    const std::string raw = std::string(1, '\0') + std::string(8, '\x7F') + std::string(1, '\x01') + std::string(8, '\x10');
    const std::string iend = chunk("IEND", "");

    const std::string good = sig + ihdr + chunk("IDAT", zip(raw)) + iend;
    size_t stream_size = 0;
    EXPECT_TRUE(check(good, &stream_size));
    EXPECT_EQ(stream_size, good.size());

    // IDAT split across two consecutive chunks is still one stream
    const std::string z = zip(raw);
    EXPECT_TRUE(check(sig + ihdr + chunk("IDAT", z.substr(0, 3)) + chunk("IDAT", z.substr(3)) + iend));

    // Empty IDAT (valid CRC), corrupt IDAT data, short image data and a bad filter byte are rejected
    EXPECT_FALSE(check(sig + ihdr + chunk("IDAT", "") + iend));
    EXPECT_FALSE(check(sig + ihdr + chunk("IDAT", std::string("\x78\x9C\xFF\xFF\xFF\xFF", 6)) + iend));
    EXPECT_FALSE(check(sig + ihdr + chunk("IDAT", zip(raw.substr(0, 9))) + iend));
    std::string bad_filter = raw;
    bad_filter[9] = '\x05';
    EXPECT_FALSE(check(sig + ihdr + chunk("IDAT", zip(bad_filter)) + iend));
    // Non-consecutive IDAT chunks and an invalid depth/colour combination are rejected
    EXPECT_FALSE(check(sig + ihdr + chunk("IDAT", z.substr(0, 3)) + chunk("tEXt", std::string("k\0v", 3)) + chunk("IDAT", z.substr(3)) + iend));
    const std::string bad_ihdr = chunk("IHDR", be32(2) + be32(2) + std::string("\x03\x06\x00\x00\x00", 5));
    EXPECT_FALSE(check(sig + bad_ihdr + chunk("IDAT", zip(raw)) + iend));

    // Bytes after IEND are not part of the stream: accepted, but excluded from stream_size
    stream_size = 0;
    EXPECT_TRUE(check(good + "TRAILING", &stream_size));
    EXPECT_EQ(stream_size, good.size());
    // Bytes after the end of the zlib stream inside IDAT are ignored, as PNG decoders do
    EXPECT_TRUE(check(sig + ihdr + chunk("IDAT", zip(raw) + "pad") + iend));
    // A second IHDR is rejected
    EXPECT_FALSE(check(sig + ihdr + ihdr + chunk("IDAT", zip(raw)) + iend));
    // Unknown ancillary chunks (lowercase first letter) are skipped, before and after the image data
    EXPECT_TRUE(check(sig + ihdr + chunk("zzZz", "x") + chunk("IDAT", zip(raw)) + chunk("abCd", "") + iend));
    // Standard ancillary chunks (here gAMA) are accepted too
    EXPECT_TRUE(check(sig + ihdr + chunk("gAMA", be32(45455)) + chunk("IDAT", zip(raw)) + iend));
    // An unknown critical chunk (uppercase first letter) makes the PNG undecodable
    EXPECT_FALSE(check(sig + ihdr + chunk("ABCD", "") + chunk("IDAT", zip(raw)) + iend));
    EXPECT_FALSE(check(sig + ihdr + chunk("IDAT", zip(raw)) + chunk("XyZw", "x") + iend));
    // Chunk types must be four ASCII letters
    EXPECT_FALSE(check(sig + ihdr + chunk("ab1d", "") + chunk("IDAT", zip(raw)) + iend));

    // Scanline layouts other than 8-bit RGBA. Raw data is all-zero rows with filter type 0.
    auto hdr = [&](uint32_t w, uint32_t h, uint8_t depth, uint8_t color, uint8_t interlace) {
        std::string body = be32(w) + be32(h);
        body += static_cast<char>(depth);
        body += static_cast<char>(color);
        body += std::string(2, '\0');
        body += static_cast<char>(interlace);
        return chunk("IHDR", body);
    };
    auto png_of = [&](const std::string& ihdr_chunk, const std::string& extra, size_t raw_bytes) {
        return sig + ihdr_chunk + extra + chunk("IDAT", zip(std::string(raw_bytes, '\0'))) + iend;
    };
    // Adam7 3x3 RGBA8: passes 1x1, -, -, 1x1, 2x1, 1x2, 3x1 -> 5 + 5 + 9 + 2*5 + 13 = 42 bytes
    EXPECT_TRUE(check(png_of(hdr(3, 3, 8, 6, 1), "", 42)));
    EXPECT_FALSE(check(png_of(hdr(3, 3, 8, 6, 1), "", 39)));  // the non-interlaced size
    EXPECT_TRUE(check(png_of(hdr(3, 3, 8, 6, 0), "", 39)));   // 3 rows of 1 + 12
    // 1-bit greyscale 3x1: one row of 1 + 1 bytes
    EXPECT_TRUE(check(png_of(hdr(3, 1, 1, 0, 0), "", 2)));
    EXPECT_FALSE(check(png_of(hdr(3, 1, 1, 0, 0), chunk("PLTE", std::string(6, '\x20')), 2))); // PLTE forbidden for grey
    // 16-bit RGB 1x1: one row of 1 + 6 bytes
    EXPECT_TRUE(check(png_of(hdr(1, 1, 16, 2, 0), "", 7)));
    EXPECT_FALSE(check(png_of(hdr(1, 1, 16, 2, 0), "", 4)));
    // 4-bit palette 2x1: one row of 1 + 1 bytes; PLTE is required, sized 1..16 entries, before IDAT
    const std::string pal2 = chunk("PLTE", std::string(6, '\x40'));
    EXPECT_TRUE(check(png_of(hdr(2, 1, 4, 3, 0), pal2, 2)));
    EXPECT_FALSE(check(png_of(hdr(2, 1, 4, 3, 0), "", 2)));
    EXPECT_FALSE(check(png_of(hdr(2, 1, 4, 3, 0), chunk("PLTE", std::string(17 * 3, '\x40')), 2)));
    EXPECT_FALSE(check(png_of(hdr(2, 1, 4, 3, 0), chunk("PLTE", std::string(5, '\x40')), 2)));
    EXPECT_FALSE(check(sig + hdr(2, 1, 4, 3, 0) + chunk("IDAT", zip(std::string(2, '\0'))) + pal2 + iend));
    // 256x256 RGBA8 inflates in several 64 KiB pieces; scanline 63 spans the first boundary
    {
        const size_t row = 1 + 256 * 4;
        std::string big(row * 256, '\0');
        EXPECT_TRUE(check(png_of(hdr(256, 256, 8, 6, 0), "", big.size())));
        std::string bad_after_boundary = big;
        bad_after_boundary[64 * row] = '\x05'; // first filter byte after the 65536-byte piece
        EXPECT_FALSE(check(sig + hdr(256, 256, 8, 6, 0) + chunk("IDAT", zip(bad_after_boundary)) + iend));
        EXPECT_FALSE(check(png_of(hdr(256, 256, 8, 6, 0), "", big.size() - 1)));
        EXPECT_FALSE(check(png_of(hdr(256, 256, 8, 6, 0), "", big.size() + 1)));
    }
    // Invalid depth for palette images, and an image too large for an icon frame
    EXPECT_FALSE(check(png_of(hdr(2, 1, 16, 3, 0), pal2, 5)));
    EXPECT_FALSE(check(png_of(hdr(65535, 65535, 8, 6, 0), "", 16)));
}

TEST(KioskImportHardeningTest, IcoEmbeddedPngMustBeComplete) {
    const std::string base_tmp = KioskHost::GetSessionDispatchImagePath() + ".hd_ico";
    const std::string src_png = base_tmp + "_src.png";
    std::vector<uint8_t> rgba(4U * 4U * 4U, 0xFF);
    ASSERT_TRUE(ImageCrawler::WriteRgbaPng(src_png, 4, 4, rgba));
    const std::string png = HdReadFile(src_png);
    ASSERT_GT(png.size(), 57U);
    EXPECT_TRUE(ArchiveImporter::IsCompletePngStream(reinterpret_cast<const uint8_t*>(png.data()), png.size()));

    auto build_ico = [](const std::string& frame) {
        std::string ico;
        const uint8_t hdr[6] = {0, 0, 1, 0, 1, 0};
        ico.append(reinterpret_cast<const char*>(hdr), 6);
        const uint32_t sz = static_cast<uint32_t>(frame.size());
        const uint8_t ent[16] = {4, 4, 0, 0, 1, 0, 32, 0,
                                 static_cast<uint8_t>(sz), static_cast<uint8_t>(sz >> 8),
                                 static_cast<uint8_t>(sz >> 16), static_cast<uint8_t>(sz >> 24),
                                 22, 0, 0, 0};
        ico.append(reinterpret_cast<const char*>(ent), 16);
        ico += frame;
        return ico;
    };

    const std::string good_ico = base_tmp + "_good.ico";
    const std::string good_out = base_tmp + "_good.png";
    KioskTestRemove(good_out.c_str());
    ASSERT_TRUE(HdWriteFile(good_ico, build_ico(png)));
    EXPECT_TRUE(ArchiveImporter::ExtractIcoToPng(good_ico, good_out));
    EXPECT_EQ(HdReadFile(good_out), png);

    // Truncated frame (IEND cut off) and a corrupted chunk CRC are both rejected, nothing written
    const std::string bad_out = base_tmp + "_bad.png";
    std::string truncated = png.substr(0, png.size() - 12);
    std::string corrupt = png;
    corrupt[corrupt.size() - 20] = static_cast<char>(corrupt[corrupt.size() - 20] ^ 0x5A);
    const std::string frames[2] = {truncated, corrupt};
    for (int i = 0; i < 2; ++i) {
        const std::string bad_ico = base_tmp + "_bad" + std::to_string(i) + ".ico";
        KioskTestRemove(bad_out.c_str());
        ASSERT_TRUE(HdWriteFile(bad_ico, build_ico(frames[i])));
        EXPECT_FALSE(ArchiveImporter::ExtractIcoToPng(bad_ico, bad_out)) << "frame " << i;
        EXPECT_FALSE(HdFileExists(bad_out)) << "frame " << i;
        KioskTestRemove(bad_ico.c_str());
    }

    // A frame with bytes after IEND is published without them
    {
        const std::string padded_ico = base_tmp + "_padded.ico";
        const std::string padded_out = base_tmp + "_padded.png";
        KioskTestRemove(padded_out.c_str());
        ASSERT_TRUE(HdWriteFile(padded_ico, build_ico(png + std::string(16, '\0'))));
        EXPECT_TRUE(ArchiveImporter::ExtractIcoToPng(padded_ico, padded_out));
        EXPECT_EQ(HdReadFile(padded_out), png);
        KioskTestRemove(padded_ico.c_str());
        KioskTestRemove(padded_out.c_str());
    }

    // A truncated 256px PNG layer next to a valid smaller DIB layer: the DIB layer is used
    {
        std::string ico;
        const uint8_t hdr[6] = {0, 0, 1, 0, 2, 0};
        ico.append(reinterpret_cast<const char*>(hdr), 6);
        const uint32_t png_sz = static_cast<uint32_t>(truncated.size());
        const uint32_t dib_sz = 40U + 2U * 2U * 4U + 2U * 4U; // header + 2x2 32bpp XOR + AND mask
        const uint32_t png_off = 6U + 32U;
        const uint32_t dib_off = png_off + png_sz;
        const uint8_t ent_png[16] = {0, 0, 0, 0, 1, 0, 32, 0,
                                     static_cast<uint8_t>(png_sz), static_cast<uint8_t>(png_sz >> 8),
                                     static_cast<uint8_t>(png_sz >> 16), static_cast<uint8_t>(png_sz >> 24),
                                     static_cast<uint8_t>(png_off), static_cast<uint8_t>(png_off >> 8), 0, 0};
        const uint8_t ent_dib[16] = {2, 2, 0, 0, 1, 0, 32, 0,
                                     static_cast<uint8_t>(dib_sz), 0, 0, 0,
                                     static_cast<uint8_t>(dib_off), static_cast<uint8_t>(dib_off >> 8), 0, 0};
        ico.append(reinterpret_cast<const char*>(ent_png), 16);
        ico.append(reinterpret_cast<const char*>(ent_dib), 16);
        ico += truncated;
        std::string dib(dib_sz, '\0');
        dib[0] = 40;            // biSize
        dib[4] = 2;             // width
        dib[8] = 4;             // height (XOR + AND)
        dib[12] = 1;            // planes
        dib[14] = 32;           // bpp
        for (size_t px = 40; px < 40 + 16; ++px) dib[px] = static_cast<char>(0x80);
        ico += dib;
        const std::string mixed_ico = base_tmp + "_mixed.ico";
        const std::string mixed_out = base_tmp + "_mixed.png";
        KioskTestRemove(mixed_out.c_str());
        ASSERT_TRUE(HdWriteFile(mixed_ico, ico));
        EXPECT_TRUE(ArchiveImporter::ExtractIcoToPng(mixed_ico, mixed_out));
        const std::string mixed_png = HdReadFile(mixed_out);
        EXPECT_TRUE(ArchiveImporter::IsCompletePngStream(reinterpret_cast<const uint8_t*>(mixed_png.data()), mixed_png.size()));
        KioskTestRemove(mixed_ico.c_str());
        KioskTestRemove(mixed_out.c_str());
    }

    KioskTestRemove(src_png.c_str());
    KioskTestRemove(good_ico.c_str());
    KioskTestRemove(good_out.c_str());
}

TEST(KioskImportHardeningTest, CueFileDirectivesParsedTheSameInBothPasses) {
    const std::string base_tmp = KioskHost::GetSessionDispatchImagePath() + ".hd_cue";
    const std::string pool_dir = base_tmp + "_pool";
    KioskTestRemove((pool_dir + "/unq_cd1.cue").c_str());
    KioskTestRemove((pool_dir + "/unq_cd1.bin").c_str());
    KioskTestRemove((pool_dir + "/wav_cd1.cue").c_str());
    KioskTestRemove((pool_dir + "/wav_cd1.bin").c_str());

    // 1. Unquoted FILE operand: launch.cue -> disc.bin (no launch.bin / launch.gog stem match)
    {
        const std::string sandbox = base_tmp + "_unq";
        std::vector<TestZipFileSpec> specs;
        specs.push_back({"launch.cue", StrToBytes("FILE disc.bin BINARY\n  TRACK 01 MODE1/2048\n    INDEX 01 00:00:00\n"), false});
        specs.push_back({"disc.bin", BuildSyntheticIso9660Bytes("UNQUOTED"), false});
        const std::string zip_path = sandbox + ".zip";
        ASSERT_TRUE(WriteSyntheticZipArchive(zip_path, specs));
        std::string err;
        ASSERT_TRUE(ArchiveImporter::ExtractZipArchive(zip_path, sandbox, err)) << err;
        std::vector<NormalizedMediaEntry> entries;
        ASSERT_TRUE(ArchiveImporter::NormalizeMediaInSandbox(sandbox, "unq", pool_dir, entries, err)) << err;
        ASSERT_EQ(entries.size(), 1U);
        EXPECT_EQ(entries[0].media_type, "CDROM_CUE");
        EXPECT_EQ(entries[0].volume_label, "UNQUOTED");
        KioskTestRemove(zip_path.c_str());
    }

    // 2. A WAVE track named like a binary never becomes the disc image
    {
        const std::string sandbox = base_tmp + "_wav";
        std::vector<TestZipFileSpec> specs;
        specs.push_back({"wav.cue", StrToBytes("FILE \"binary.wav\" WAVE\n  TRACK 01 AUDIO\n"
                                               "FILE \"missing.bin\" BINARY\n  TRACK 02 MODE1/2048\n"), false});
        specs.push_back({"binary.wav", StrToBytes("RIFF_mock_wave"), false});
        const std::string zip_path = sandbox + ".zip";
        ASSERT_TRUE(WriteSyntheticZipArchive(zip_path, specs));
        std::string err;
        ASSERT_TRUE(ArchiveImporter::ExtractZipArchive(zip_path, sandbox, err)) << err;
        std::vector<NormalizedMediaEntry> entries;
        ASSERT_TRUE(ArchiveImporter::NormalizeMediaInSandbox(sandbox, "wav", pool_dir, entries, err)) << err;
        EXPECT_TRUE(entries.empty());
        EXPECT_FALSE(HdFileExists(pool_dir + "/wav_cd1.bin"));
        KioskTestRemove((sandbox + "/wav.cue").c_str());
        KioskTestRemove((sandbox + "/binary.wav").c_str());
        KioskTestRemove(zip_path.c_str());
    }
    KioskTestRemove((pool_dir + "/unq_cd1.cue").c_str());
    KioskTestRemove((pool_dir + "/unq_cd1.bin").c_str());
}

TEST(KioskImportHardeningTest, MediaNormalizerCleansUpFailuresAndNeverOverwritesPoolMedia) {
    const std::string base_tmp = KioskHost::GetSessionDispatchImagePath() + ".hd_media";
    const std::string pool_dir = base_tmp + "_pool";
    ASSERT_TRUE(KioskHost::EnsureDirectoryRecursive(pool_dir));

    // 1. Multi-track CUE whose second BIN is missing: track 1 was already copied, then removed
    {
        KioskTestRemove((pool_dir + "/multi_cd1.bin").c_str());
        KioskTestRemove((pool_dir + "/multi_cd1.cue").c_str());
        const std::string sandbox = base_tmp + "_multi";
        std::vector<TestZipFileSpec> specs;
        specs.push_back({"multi.cue", StrToBytes("FILE \"t1.bin\" BINARY\n  TRACK 01 MODE1/2048\n"
                                                 "FILE \"t2.bin\" BINARY\n  TRACK 02 MODE1/2048\n"), false});
        specs.push_back({"t1.bin", BuildSyntheticIso9660Bytes("MULTI"), false});
        const std::string zip_path = sandbox + ".zip";
        ASSERT_TRUE(WriteSyntheticZipArchive(zip_path, specs));
        std::string err;
        ASSERT_TRUE(ArchiveImporter::ExtractZipArchive(zip_path, sandbox, err)) << err;
        std::vector<NormalizedMediaEntry> entries;
        std::vector<std::string> created;
        EXPECT_FALSE(ArchiveImporter::NormalizeMediaInSandbox(sandbox, "multi", pool_dir, entries, err, &created));
        EXPECT_NE(err.find("missing binary track"), std::string::npos) << err;
        EXPECT_TRUE(entries.empty());
        EXPECT_TRUE(created.empty());
        EXPECT_FALSE(HdFileExists(pool_dir + "/multi_cd1.bin"));
        EXPECT_FALSE(HdFileExists(pool_dir + "/multi_cd1.cue"));
        EXPECT_TRUE(HdFileExists(sandbox + "/t1.bin")); // Sources are never removed on failure
        KioskTestRemove((sandbox + "/t1.bin").c_str());
        KioskTestRemove((sandbox + "/multi.cue").c_str());
        KioskTestRemove(zip_path.c_str());
    }

    // 2. Every candidate ISO name is taken: fail instead of truncating existing pool media
    {
        const std::string first = pool_dir + "/full_cd1.iso";
        KioskTestRemove((pool_dir + "/full_1000_cd1.iso").c_str());
        ASSERT_TRUE(HdWriteFile(first, "EXISTING_POOL_MEDIA"));
        for (int dup = 2; dup <= 999; ++dup) {
            ASSERT_TRUE(HdWriteFile(pool_dir + "/full_" + std::to_string(dup) + "_cd1.iso", "x"));
        }
        const std::string sandbox = base_tmp + "_full";
        std::vector<TestZipFileSpec> specs;
        specs.push_back({"DISC.ISO", BuildSyntheticIso9660Bytes("FULL"), false});
        const std::string zip_path = sandbox + ".zip";
        ASSERT_TRUE(WriteSyntheticZipArchive(zip_path, specs));
        std::string err;
        ASSERT_TRUE(ArchiveImporter::ExtractZipArchive(zip_path, sandbox, err)) << err;
        std::vector<NormalizedMediaEntry> entries;
        EXPECT_FALSE(ArchiveImporter::NormalizeMediaInSandbox(sandbox, "full", pool_dir, entries, err));
        EXPECT_NE(err.find("Could not allocate"), std::string::npos) << err;
        EXPECT_EQ(HdReadFile(first), "EXISTING_POOL_MEDIA");
        KioskTestRemove(first.c_str());
        for (int dup = 2; dup <= 999; ++dup) {
            KioskTestRemove((pool_dir + "/full_" + std::to_string(dup) + "_cd1.iso").c_str());
        }
        KioskTestRemove((sandbox + "/DISC.ISO").c_str());
        KioskTestRemove(zip_path.c_str());
    }
}

TEST_F(KioskDatabaseFixture, ImportFailureAfterMediaStageRemovesPoolFilesAndRows) {
    const std::string base_tmp = KioskHost::GetSessionDispatchImagePath() + ".hd_import";
    const std::string zip_path = base_tmp + ".zip";
    const std::string data_root = base_tmp + "_root";
    const std::string slug = ArchiveImporter::MakeSlug("Disc Only", 8);
    const std::string pool_iso = data_root + "/media_pool/" + slug + "_cd1.iso";
    KioskTestRemove(pool_iso.c_str());

    // Media normalizes and registers, then the import fails: there is no launchable executable
    std::vector<TestZipFileSpec> specs;
    specs.push_back({"GAME/goggame-1.info", StrToBytes("{\"name\":\"Disc Only\",\"gameId\":\"1\"}"), false});
    specs.push_back({"GAME/DISC.ISO", BuildSyntheticIso9660Bytes("DISC_ONLY"), false});
    specs.push_back({"GAME/README.TXT", StrToBytes("no executable here"), false});
    ASSERT_TRUE(WriteSyntheticZipArchive(zip_path, specs));

    IngestOptions opts;
    opts.source_path = zip_path;
    opts.deploy_mode = IngestDeployMode::APPLIANCE_CONTAINER;
    opts.kiosk_data_root = data_root;
    IngestResult res = ArchiveImporter::ImportArchive(KioskDatabase::GetInstance(), opts);
    EXPECT_FALSE(res.success);
    EXPECT_NE(res.error_message.find("No launchable executable"), std::string::npos) << res.error_message;
    // The media stage ran (it wrote the pool file), but its rows wait for publication
    EXPECT_EQ(res.media_registered_count, 0);
    EXPECT_TRUE(KioskDatabase::GetInstance().GetAllMedia().empty());
    EXPECT_FALSE(HdFileExists(pool_iso)); // And the file was removed again

    KioskTestRemove(zip_path.c_str());
}

TEST_F(KioskDatabaseFixture, Phase7ModeAApplianceContainerEndToEnd) {
    const std::string base_tmp = KioskHost::GetSessionDispatchImagePath() + ".p7_modea";
    const std::string zip_path = base_tmp + ".zip";
    const std::string data_root = base_tmp + "_root";

    std::vector<uint8_t> fake_exe(128, 0x90);
    fake_exe[0] = 'M'; fake_exe[1] = 'Z';

    std::vector<TestZipFileSpec> specs;
    specs.push_back({"EOB/EOB.EXE", fake_exe, true});
    specs.push_back({"EOB/DOSBOX/DOSBox.exe", StrToBytes("MZ_CRUFT"), false});
    specs.push_back({"EOB/SDL.dll", StrToBytes("MZ_CRUFT"), false});
    specs.push_back({"EOB/__support/app/dosbox_eob1.conf", StrToBytes("[dosbox]\nmachine=svga_s3\n[cpu]\ncycles=fixed 6000\n"), true});
    specs.push_back({"EOB/__support/app/dosbox_eob1_single.conf", StrToBytes("[autoexec]\nmount C \"..\\..\"\nc:\neob.exe\nexit\n"), true});
    specs.push_back({"EOB/goggame-1432575012.info", StrToBytes("{\"name\":\"Eye of the Beholder\",\"gameId\":\"1432575012\",\"releaseDate\":\"1991-01-01\"}"), false});
    specs.push_back({"EOB/DISC.GOG", BuildSyntheticIso9660Bytes("EOB_CD1"), false});
    ASSERT_TRUE(WriteSyntheticZipArchive(zip_path, specs));

    IngestOptions opts;
    opts.source_path = zip_path;
    opts.deploy_mode = IngestDeployMode::APPLIANCE_CONTAINER;
    opts.kiosk_data_root = data_root;

    IngestResult res = ArchiveImporter::ImportArchive(KioskDatabase::GetInstance(), opts);
    ASSERT_TRUE(res.success) << res.error_message;
    EXPECT_EQ(res.title, "Eye of the Beholder");
    EXPECT_EQ(res.archetype_id, KioskArchetypes::DX_386);
    EXPECT_EQ(res.media_registered_count, 1);
    EXPECT_EQ(res.caddy_bindings_count, 1);

    CatalogItemRecord item;
    ASSERT_TRUE(KioskDatabase::GetInstance().GetItem(res.catalog_item_id, item));
    EXPECT_EQ(item.launch_mechanism, LaunchMechanism::INTEGRATED_AUTOEXEC);
    EXPECT_EQ(item.guest_executable, "EOB.EXE");
    EXPECT_EQ(item.source_origin, "GOG_IMPORT");
    EXPECT_FALSE(item.host_container_dir.empty());

    // Verify wrapper cruft was stripped from deployed container
    KioskTestIfstream cruft_check((item.host_container_dir + "/SDL.dll").c_str());
    EXPECT_FALSE(cruft_check.is_open());
    KioskTestIfstream game_check((item.host_container_dir + "/EOB.EXE").c_str());
    EXPECT_TRUE(game_check.is_open());

    KioskTestRemove(zip_path.c_str());
}

// ----------------------------------------------------------------------------
// Phase 9 part 13: every default data path comes from KioskHost::GetDataRootDir()
// ----------------------------------------------------------------------------

namespace {

// Points the data root at a fresh folder with a non-ASCII name (a profile such as C:\Users\Jöns),
// restoring the environment and removing the folder afterwards
struct KioskTestDataRootEnv {
    std::string dir; // UTF-8
#if defined(_WIN32)
    bool had_old = false;
    std::wstring old;
#else
    bool had_old = false;
    std::string old;
#endif
    KioskTestDataRootEnv() {
        dir = KioskHost::GetSessionDispatchImagePath() + ".p13_J\xC3\xB6ns";
        kiosk_import::RemoveTreeRecursive(dir);
#if defined(_WIN32)
        const wchar_t* cur = _wgetenv(L"LOCALAPPDATA");
        had_old = (cur != nullptr);
        if (cur) old = cur;
        _wputenv_s(L"LOCALAPPDATA", kiosk_import::Utf8ToWide(dir).c_str());
#else
        const char* cur = std::getenv("XDG_DATA_HOME");
        had_old = (cur != nullptr);
        if (cur) old = cur;
        setenv("XDG_DATA_HOME", dir.c_str(), 1);
#endif
    }
    ~KioskTestDataRootEnv() {
#if defined(_WIN32)
        _wputenv_s(L"LOCALAPPDATA", had_old ? old.c_str() : L""); // "" removes it
#else
        if (had_old) setenv("XDG_DATA_HOME", old.c_str(), 1); else unsetenv("XDG_DATA_HOME");
#endif
        kiosk_import::RemoveTreeRecursive(dir);
    }
};

bool KioskTestStartsWith(const std::string& s, const std::string& prefix) {
    return s.compare(0, prefix.size(), prefix) == 0;
}

} // namespace

TEST_F(KioskDatabaseFixture, DataRootImportsGoUnderTheHostDataRoot) {
    KioskTestDataRootEnv env;
    const std::string root = kiosk_import::NormalizeSlashes(KioskHost::GetDataRootDir());
#if defined(_WIN32)
    ASSERT_NE(std::string::npos, root.find("J\xC3\xB6ns")) << root; // The host reads it as UTF-8
#endif
    const std::string zip_path = KioskHost::GetSessionDispatchImagePath() + ".p13_import.zip";
    std::vector<uint8_t> fake_exe(128, 0x90);
    fake_exe[0] = 'M'; fake_exe[1] = 'Z';
    std::vector<TestZipFileSpec> specs;
    specs.push_back({"ROOT/ROOT.EXE", fake_exe, true});
    specs.push_back({"ROOT/PLAYME.EXE", fake_exe, true});
    specs.push_back({"ROOT/goggame-13.info", StrToBytes("{\"name\":\"Root Test\",\"gameId\":\"13\"}"), false});
    // Only this conf says to run PLAYME.EXE: an unread conf leaves the guess to the heuristics
    specs.push_back({"ROOT/dosbox_root.conf", StrToBytes("[autoexec]\nmount C \".\"\nc:\nplayme.exe\nexit\n"), false});
    ASSERT_TRUE(WriteSyntheticZipArchive(zip_path, specs));

    IngestOptions opts;
    opts.source_path = zip_path;
    opts.deploy_mode = IngestDeployMode::APPLIANCE_CONTAINER; // kiosk_data_root left empty
    const IngestResult res = ArchiveImporter::ImportArchive(KioskDatabase::GetInstance(), opts);
    KioskTestRemove(zip_path.c_str());
    struct DeployCleanup { // On POSIX the root may be /var/lib/dosbox-kiosk, outside env.dir
        std::string dir;
        ~DeployCleanup() { if (!dir.empty()) kiosk_import::RemoveTreeRecursive(dir); }
    } deploy_cleanup{res.deployed_path};
    ASSERT_TRUE(res.success) << res.error_message;
    EXPECT_TRUE(KioskTestStartsWith(kiosk_import::NormalizeSlashes(res.deployed_path), root))
        << res.deployed_path << " is not under " << root;
    EXPECT_TRUE(kiosk_import::IsDirectory(res.deployed_path)) << res.deployed_path;
    CatalogItemRecord item;
    ASSERT_TRUE(KioskDatabase::GetInstance().GetItem(res.catalog_item_id, item));
    EXPECT_EQ("PLAYME.EXE", item.guest_executable); // The conf was read from the non-ASCII root
}

TEST(KioskDataRootTest, ScanIconsAndNewHddsGoUnderTheHostDataRoot) {
    KioskTestDataRootEnv env;
    EXPECT_EQ(KioskHost::GetIconCacheDir(), ImageCrawler::GetDefaultIconCacheDir());
    const std::string hdd = ViewWizard::GetInstance().GenerateDefaultHddPath("Doom Rig", "mach-1234");
    EXPECT_TRUE(KioskTestStartsWith(hdd, KioskHost::JoinPath(KioskHost::GetMachinesDir(), "")))
        << hdd << " is not under " << KioskHost::GetMachinesDir();

    // The wizard creates the image at that UTF-8 path, not at a code-page-mangled one. On POSIX
    // a writable /var/lib/dosbox-kiosk outranks XDG_DATA_HOME, so remove it explicitly.
    struct HddCleanup {
        std::string path;
        ~HddCleanup() { KioskHost::RemoveFile(path); }
    } hdd_cleanup{hdd};
    KioskHost::RemoveFile(hdd);
    std::string chs;
    ASSERT_EQ(HddCreateStatus::OK, ViewWizard::CreateBlankHddImageEx(hdd, 1, chs));
    EXPECT_TRUE(KioskHost::FileExists(hdd)) << hdd;
    EXPECT_EQ(HddCreateStatus::ALREADY_EXISTS, ViewWizard::CreateBlankHddImageEx(hdd, 1, chs));
}

// A FAT disk image that merely ends in .BAT (64 KB or more) is hooked as a disk image (Mode 2),
// not refused as an oversized AUTOEXEC.BAT
TEST(KioskHostPathTest, LargeBatNamedImageIsHookedAsADiskImage) {
    std::vector<DispatchFileEntry> seed_files;
    DispatchFileEntry autoexec_entry;
    autoexec_entry.filename_8_3 = "AUTOEXEC.BAT";
    const std::string seed = "@ECHO OFF\r\n";
    autoexec_entry.data.assign(seed.begin(), seed.end());
    seed_files.push_back(autoexec_entry);
    std::vector<uint8_t> disk_img;
    ASSERT_TRUE(BootInjector::GetInstance().BuildFat12ImageInMemory(seed_files, disk_img));
    ASSERT_GE(disk_img.size(), 65536u);

    const std::string path = KioskHost::GetSessionDispatchImagePath() + ".p13_image.bat";
    struct Cleanup {
        std::string path;
        ~Cleanup() { KioskHost::RemoveFile(path); }
    } cleanup{path};
    ASSERT_TRUE(KioskHost::WriteStringToFile(path, std::string(disk_img.begin(), disk_img.end())));
    EXPECT_TRUE(BootInjector::GetInstance().EnsureOneTimeAutoexecHook(path));

    std::string after;
    ASSERT_TRUE(KioskHost::ReadFileToString(path, after));
    std::vector<uint8_t> img(after.begin(), after.end());
    std::vector<uint8_t> autoexec;
    ASSERT_TRUE(BootInjector::GetInstance().ReadFileFromFat12Image(img, "AUTOEXEC.BAT", autoexec));
    EXPECT_NE(std::string::npos, std::string(autoexec.begin(), autoexec.end()).find("KIOSKGO.BAT"));
}

// The UTF-8 file helpers, and the form of a path handed to DOSBox-X (which opens host paths
// through the ANSI or DOS code page): run in a folder with a non-ASCII name
TEST(KioskHostPathTest, Utf8FileHelpersAndEmulatorPaths) {
    const std::string dir = KioskHost::GetSessionDispatchImagePath() + ".p13_files_J\xC3\xB6ns";
    struct Cleanup {
        std::string dir;
        ~Cleanup() { kiosk_import::RemoveTreeRecursive(dir); }
    } cleanup{dir};
    kiosk_import::RemoveTreeRecursive(dir);
    ASSERT_TRUE(KioskHost::EnsureDirectoryRecursive(dir));
    const std::string a = KioskHost::JoinPath(dir, "a.txt");
    const std::string b = KioskHost::JoinPath(dir, "b.txt");

    ASSERT_TRUE(KioskHost::WriteStringToFile(a, "first"));
    std::string text;
    ASSERT_TRUE(KioskHost::ReadFileToString(a, text));
    EXPECT_EQ("first", text);
    EXPECT_FALSE(KioskHost::ReadFileToString(a, text, 3)); // Over the cap: fails, nothing kept
    EXPECT_TRUE(text.empty());

    std::FILE* f = KioskHost::CreateNewFile(b);
    ASSERT_TRUE(f != nullptr);
    std::fputs("second", f);
    std::fclose(f);
    EXPECT_TRUE(KioskHost::CreateNewFile(b) == nullptr); // Exclusive
    const std::string c = KioskHost::JoinPath(dir, "c.txt");
    ASSERT_TRUE(KioskHost::RenameFile(a, c));
    EXPECT_FALSE(KioskHost::FileExists(a));
    ASSERT_TRUE(KioskHost::ReadFileToString(c, text));
    EXPECT_EQ("first", text);
    EXPECT_TRUE(KioskHost::RemoveFile(c));
    ASSERT_TRUE(KioskHost::WriteStringToFile(a, "third"));
    ASSERT_TRUE(KioskHost::MoveFileReplacing(a, b)); // Replaces an existing target
    ASSERT_TRUE(KioskHost::ReadFileToString(b, text));
    EXPECT_EQ("third", text);
    EXPECT_FALSE(KioskHost::FileExists(a));
    EXPECT_TRUE(KioskHost::RemoveFile(b));
    EXPECT_FALSE(KioskHost::FileExists(b));

    // ASCII and missing paths pass through unchanged
    EXPECT_EQ("C:\\games\\abs", KioskHost::GetEmulatorPath("C:\\games\\abs"));
    EXPECT_EQ(b, KioskHost::GetEmulatorPath(b));
#if defined(_WIN32)
    ASSERT_TRUE(KioskHost::WriteStringToFile(b, "for dosbox"));
    const std::string emu = KioskHost::GetEmulatorPath(b);
    if (emu == b) {
        GTEST_SKIP() << "8.3 short names are disabled on this volume";
    }
    for (size_t i = 0; i < emu.size(); ++i) {
        ASSERT_LT(static_cast<unsigned char>(emu[i]), 0x80) << emu;
    }
    std::FILE* narrow = KioskHost::OpenFile(emu.c_str(), "rb"); // As DOSBox-X opens it
    ASSERT_TRUE(narrow != nullptr) << emu;
    char buf[16] = {0};
    EXPECT_EQ(10u, std::fread(buf, 1, sizeof(buf), narrow));
    std::fclose(narrow);
    EXPECT_EQ(std::string("for dosbox"), std::string(buf, 10));

    // A folder named exactly like a profile ("Jöns" is already 8 characters or fewer) and the
    // forward-slash form imported games are stored in
    const std::string profile = KioskHost::JoinPath(dir, "J\xC3\xB6ns");
    ASSERT_TRUE(KioskHost::EnsureDirectoryRecursive(profile));
    std::string profile_fwd = profile;
    std::replace(profile_fwd.begin(), profile_fwd.end(), '\\', '/');
    for (const std::string& form : {profile, profile_fwd}) {
        const std::string emu_dir = KioskHost::GetEmulatorPath(form);
        for (size_t i = 0; i < emu_dir.size(); ++i) {
            ASSERT_LT(static_cast<unsigned char>(emu_dir[i]), 0x80) << form << " -> " << emu_dir;
        }
        DWORD attrs = GetFileAttributesA(emu_dir.c_str()); // As DOSBox-X's MOUNT checks it
        EXPECT_TRUE(attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) << emu_dir;
    }

    // The synthesizer mounts a non-ASCII container in that form
    MachineRecord m;
    m.id = "mach-p13";
    m.archetype_id = KioskArchetypes::DX_386;
    m.boot_mode = BootMode::INTEGRATED_DOS;
    CatalogItemRecord item;
    item.id = "game-p13";
    item.host_container_dir = dir;
    item.guest_working_dir = "C:\\";
    item.guest_executable = "GAME.EXE";
    const std::string conf = ConfigSynthesizer::GetInstance().SynthesizeAutoexec(m, &item, {});
    EXPECT_NE(std::string::npos, conf.find("MOUNT C \"" + KioskHost::GetEmulatorPath(dir) + "\""))
        << conf;
    EXPECT_EQ(std::string::npos, conf.find("J\xC3\xB6ns")) << conf;
#endif
}

TEST_F(KioskDatabaseFixture, Phase7ModeBFat16HddInjectionAndPathPatching) {
    const std::string base_tmp = KioskHost::GetSessionDispatchImagePath() + ".p7_modeb";
    const std::string hdd_path = base_tmp + "_hdd.img";
    const std::string zip_path = base_tmp + ".zip";
    const std::string data_root = base_tmp + "_root";

    ASSERT_TRUE(WriteSyntheticFat16HddImage(hdd_path));

    MachineRecord mach;
    mach.id = "mach-p7-modeb";
    mach.display_name = "My 1993 486DX2";
    mach.archetype_id = KioskArchetypes::DX2_486;
    mach.archetype_tier = 4;
    mach.boot_mode = BootMode::REAL_HDD_BOOT;
    mach.os_installed = true;
    mach.primary_hdd_path = hdd_path;
    ASSERT_TRUE(KioskDatabase::GetInstance().InsertMachine(mach));

    std::vector<uint8_t> fake_exe(128, 0x90);
    fake_exe[0] = 'M'; fake_exe[1] = 'Z';

    std::vector<TestZipFileSpec> specs;
    specs.push_back({"KQ6/SIERRA.EXE", fake_exe, true});
    specs.push_back({"KQ6/RESOURCE.CFG", StrToBytes("patchDir=C:\\\ncdrom=D:\\\n"), false});
    specs.push_back({"KQ6/dosbox_kq6.conf", StrToBytes("[autoexec]\nmount C \".\"\nc:\nsierra.exe\nexit\n"), false});
    ASSERT_TRUE(WriteSyntheticZipArchive(zip_path, specs));

    IngestOptions opts;
    opts.source_path = zip_path;
    opts.deploy_mode = IngestDeployMode::HDD_INJECT;
    opts.target_machine_id = mach.id;
    opts.kiosk_data_root = data_root;

    IngestResult res = ArchiveImporter::ImportArchive(KioskDatabase::GetInstance(), opts);
    ASSERT_TRUE(res.success) << res.error_message;
    EXPECT_EQ(res.config_files_patched, 1);

    // Verify injected files & patched RESOURCE.CFG can be read back via Phase 6 FatReadOnlyVfs
    FatReadOnlyVfs vfs;
    ASSERT_TRUE(vfs.OpenImageFile(hdd_path));
    FatDirEntry exe_ent;
    ASSERT_TRUE(vfs.FindPath(res.deployed_path + "\\SIERRA.EXE", exe_ent));
    FatDirEntry cfg_ent;
    ASSERT_TRUE(vfs.FindPath(res.deployed_path + "\\RESOURCE.CFG", cfg_ent));

    std::vector<uint8_t> cfg_bytes;
    ASSERT_TRUE(vfs.ReadFile(cfg_ent, cfg_bytes));
    std::string cfg_text(reinterpret_cast<const char*>(cfg_bytes.data()), cfg_bytes.size());
    EXPECT_NE(cfg_text.find("patchDir=" + res.deployed_path + "\\"), std::string::npos);
    EXPECT_NE(cfg_text.find("cdrom=D:\\"), std::string::npos);
    vfs.Close();

    KioskTestRemove(hdd_path.c_str());
    KioskTestRemove(zip_path.c_str());
}

TEST_F(KioskDatabaseFixture, Phase7SteamSubdirDosExecutableSkipsWin32WrapperAndHonorsArchetypeOverride) {
    const std::string base_tmp = KioskHost::GetSessionDispatchImagePath() + ".p7_indy";
    const std::string zip_path = base_tmp + ".zip";
    const std::string data_root = base_tmp + "_root";

    // Build a realistic Win32 PE wrapper (like Steam's root launcher) + real DOS MZ inside ATLANTIS/
    std::vector<uint8_t> win32_pe(256, 0);
    win32_pe[0] = 'M'; win32_pe[1] = 'Z';
    TestWriteLe32(win32_pe.data() + 0x3C, 0x80);
    win32_pe[0x80] = 'P'; win32_pe[0x81] = 'E'; win32_pe[0x82] = 0; win32_pe[0x83] = 0;

    std::vector<uint8_t> dos_mz(40000, 0x90);
    dos_mz[0] = 'M'; dos_mz[1] = 'Z';

    std::vector<TestZipFileSpec> specs;
    specs.push_back({"Indiana Jones and the Fate of Atlantis/Indiana Jones and the Fate of Atlantis.exe", win32_pe, false});
    specs.push_back({"Indiana Jones and the Fate of Atlantis/testapp.exe", win32_pe, false});
    specs.push_back({"Indiana Jones and the Fate of Atlantis/ATLANTIS/ATLANTIS.EXE", dos_mz, true});
    specs.push_back({"Indiana Jones and the Fate of Atlantis/ATLANTIS/HELPME.EXE", std::vector<uint8_t>{'M','Z',0x90,0x90}, false});
    ASSERT_TRUE(WriteSyntheticZipArchive(zip_path, specs));

    IngestOptions opts;
    opts.source_path = zip_path;
    opts.deploy_mode = IngestDeployMode::APPLIANCE_CONTAINER;
    opts.archetype_override = KioskArchetypes::AT_286;
    opts.kiosk_data_root = data_root;

    IngestResult res = ArchiveImporter::ImportArchive(KioskDatabase::GetInstance(), opts);
    ASSERT_TRUE(res.success) << res.error_message;
    EXPECT_EQ(res.archetype_id, KioskArchetypes::AT_286);

    CatalogItemRecord item;
    ASSERT_TRUE(KioskDatabase::GetInstance().GetItem(res.catalog_item_id, item));
    EXPECT_EQ(item.guest_working_dir, "C:\\ATLANTIS");
    EXPECT_EQ(item.guest_executable, "ATLANTIS.EXE");

    // Verify testapp.exe was stripped
    KioskTestIfstream testapp_check((item.host_container_dir + "/testapp.exe").c_str());
    EXPECT_FALSE(testapp_check.is_open());

    KioskTestRemove(zip_path.c_str());
}

TEST(KioskFilePickerTest, MatchesImportAndMediaPoolExtensions) {
    // Import archive filter (.exe / .zip)
    EXPECT_TRUE(ViewCarousel::MatchesFilePickerFilter("setup_doom.exe", ViewCarousel::FilePickerTarget::IMPORT_ARCHIVE));
    EXPECT_TRUE(ViewCarousel::MatchesFilePickerFilter("GAME.ZIP", ViewCarousel::FilePickerTarget::IMPORT_ARCHIVE));
    EXPECT_FALSE(ViewCarousel::MatchesFilePickerFilter("disk1.img", ViewCarousel::FilePickerTarget::IMPORT_ARCHIVE));
    EXPECT_FALSE(ViewCarousel::MatchesFilePickerFilter("readme.txt", ViewCarousel::FilePickerTarget::IMPORT_ARCHIVE));

    // Media pool filter (.img, .ima, .iso, .cue, .bin, .vfd, .flp)
    EXPECT_TRUE(ViewCarousel::MatchesFilePickerFilter("dos622_disk1.img", ViewCarousel::FilePickerTarget::MEDIA_POOL));
    EXPECT_TRUE(ViewCarousel::MatchesFilePickerFilter("BOOTDISK.IMA", ViewCarousel::FilePickerTarget::MEDIA_POOL));
    EXPECT_TRUE(ViewCarousel::MatchesFilePickerFilter("myst.iso", ViewCarousel::FilePickerTarget::MEDIA_POOL));
    EXPECT_TRUE(ViewCarousel::MatchesFilePickerFilter("quake.CUE", ViewCarousel::FilePickerTarget::MEDIA_POOL));
    EXPECT_TRUE(ViewCarousel::MatchesFilePickerFilter("quake.bin", ViewCarousel::FilePickerTarget::MEDIA_POOL));
    EXPECT_TRUE(ViewCarousel::MatchesFilePickerFilter("floppy.vfd", ViewCarousel::FilePickerTarget::MEDIA_POOL));
    EXPECT_TRUE(ViewCarousel::MatchesFilePickerFilter("floppy.flp", ViewCarousel::FilePickerTarget::MEDIA_POOL));
    EXPECT_FALSE(ViewCarousel::MatchesFilePickerFilter("setup_doom.exe", ViewCarousel::FilePickerTarget::MEDIA_POOL));
    EXPECT_FALSE(ViewCarousel::MatchesFilePickerFilter("archive.zip", ViewCarousel::FilePickerTarget::MEDIA_POOL));
    EXPECT_FALSE(ViewCarousel::MatchesFilePickerFilter("notes.txt", ViewCarousel::FilePickerTarget::MEDIA_POOL));
}

TEST(KioskFilePickerTest, MediaPoolBatchAddAndLastDirectoryPersistence) {
    ASSERT_TRUE(KioskDatabase::GetInstance().Open(":memory:"));

    std::string temp_dir = "/tmp";
#if defined(_WIN32)
    if (const char* td = std::getenv("TEMP")) {
        temp_dir = td;
        while (temp_dir.size() > 3 && (temp_dir.back() == '\\' || temp_dir.back() == '/')) {
            temp_dir.pop_back();
        }
    }
    const std::string sep = "\\";
#else
    const std::string sep = "/";
#endif

    // Create two synthetic 1.44MB floppy images in temp_dir
    const std::string img1 = temp_dir + sep + "kiosk_batch_disk1.img";
    const std::string img2 = temp_dir + sep + "kiosk_batch_disk2.img";
    const std::string missing = temp_dir + sep + "kiosk_batch_missing_999.img";
    {
        std::vector<uint8_t> zeros(1474560u, 0);
        KioskTestOfstream f1(img1.c_str(), std::ios::binary | std::ios::trunc);
        f1.write(reinterpret_cast<const char*>(zeros.data()), static_cast<std::streamsize>(zeros.size()));
        KioskTestOfstream f2(img2.c_str(), std::ios::binary | std::ios::trunc);
        f2.write(reinterpret_cast<const char*>(zeros.data()), static_cast<std::streamsize>(zeros.size()));
    }

    // Batch add both images + one missing file in one call
    std::vector<std::string> batch;
    batch.push_back(img1);
    batch.push_back(img2);
    batch.push_back(missing);
    int already = 0;
    int failed = 0;
    const int added = ViewCarousel::AddMultipleMediaFilesToPool(batch, already, failed);
    EXPECT_EQ(added, 2);
    EXPECT_EQ(already, 0);
    EXPECT_EQ(failed, 1);
    EXPECT_EQ(KioskDatabase::GetInstance().GetAllMedia().size(), 2u);

    // Re-adding the same two images should report them as already existing (zero duplicates)
    int already2 = 0;
    int failed2 = 0;
    std::vector<std::string> batch2;
    batch2.push_back(img1);
    batch2.push_back(img2);
    EXPECT_EQ(ViewCarousel::AddMultipleMediaFilesToPool(batch2, already2, failed2), 0);
    EXPECT_EQ(already2, 2);
    EXPECT_EQ(failed2, 0);

    // Verify picker remembers last browsed directory when reopened with empty initial_dir
    ViewCarousel& vc = ViewCarousel::GetInstance();
    vc.OpenFilePickerForTest(temp_dir, ViewCarousel::FilePickerTarget::MEDIA_POOL);
    EXPECT_EQ(vc.GetLastMediaPickerDir(), temp_dir);

    vc.OpenFilePickerForTest("", ViewCarousel::FilePickerTarget::MEDIA_POOL);
    EXPECT_EQ(vc.GetCurrentPickerDir(), temp_dir);
    vc.ResetTransientModals();

    KioskTestRemove(img1.c_str());
    KioskTestRemove(img2.c_str());
    KioskDatabase::GetInstance().Close();
}

TEST(KioskWizardTest, SelectingGuestOSAutoSwitchesToRealHddBoot) {
    ASSERT_TRUE(KioskDatabase::GetInstance().Open(":memory:"));

    ViewWizard& wiz = ViewWizard::GetInstance();
    wiz.Reset();
    ASSERT_TRUE(wiz.SelectArchetype(KioskArchetypes::DX2_486));
    ASSERT_EQ(wiz.GetDraftMachine().boot_mode, BootMode::INTEGRATED_DOS);

    std::string err;
    ASSERT_TRUE(wiz.SelectOSDistribution("MSDOS_622", err)) << err;
    EXPECT_EQ(wiz.GetDraftMachine().boot_mode, BootMode::REAL_HDD_BOOT);
    EXPECT_FALSE(wiz.GetDraftMachine().primary_hdd_chs.empty());
    EXPECT_TRUE(wiz.GetCreateBlankHddOnDisk());

    // Verify Windows 3.1 (WIN310) is also seeded and compatible with 486DX2
    ASSERT_TRUE(wiz.SelectOSDistribution("WIN310", err)) << err;
    EXPECT_EQ(wiz.GetDraftMachine().os_id, "WIN310");
    EXPECT_EQ(wiz.GetDraftMachine().boot_mode, BootMode::REAL_HDD_BOOT);

    KioskDatabase::GetInstance().Close();
}

// A disk image that holds an installed DOS: IO.SYS in the root of a FAT volume with a boot
// signature. A signature alone does not count as an installed OS (PR #32 review).
static bool KioskTestWriteInstalledDosDisk(const std::string& path) {
    DispatchFileEntry io;
    io.filename_8_3 = "IO.SYS";
    io.data.assign(64, 0x90);
    std::vector<uint8_t> img;
    if (!BootInjector::GetInstance().BuildFat12ImageInMemory({io}, img)) return false;
    img[510] = 0x55;
    img[511] = 0xAA;
    KioskTestOfstream ofs(path.c_str(), std::ios::binary | std::ios::trunc);
    ofs.write(reinterpret_cast<const char*>(img.data()), static_cast<std::streamsize>(img.size()));
    return ofs.good();
}

// Part 24 (§9.1): MS-DOS 6.22 Setup restarts with a JMP to F000:FFF0. In a booted guest that
// reset runs through the BIOS POST into a fresh DOS kernel boot and never reaches sdlmain's
// reboot_machine branch, so the stale [autoexec] put Setup Disk 1 back in A: and booted it
// again after the user had ejected it. The DOS kernel boot that follows a guest OS boot now
// rebuilds [autoexec] from the live drives, once per guest boot.
TEST(KioskRebootTest, DosKernelBootAfterAGuestBootRebuildsAutoexecFromLiveDrives) {
    ASSERT_TRUE(KioskDatabase::GetInstance().Open(":memory:"));
    const std::string hdd_path = KioskHost::GetSessionDispatchImagePath() + ".post_reboot_hdd.img";
    ASSERT_TRUE(KioskTestWriteInstalledDosDisk(hdd_path));
    MediaPoolRecord disk1;
    disk1.id = "med-post-d1";
    disk1.file_path = "dos622_disk1.img";
    disk1.media_type = "FLOPPY_35_1440K";
    disk1.label_title = "MS-DOS 6.22 Disk 1";
    ASSERT_TRUE(KioskDatabase::GetInstance().InsertMedia(disk1));
    MachineRecord mach;
    mach.id = "mach-post-reboot";
    mach.display_name = "POST Reboot Rig";
    mach.archetype_id = KioskArchetypes::DX_386;
    mach.archetype_tier = 3;
    mach.os_id = "MSDOS_622";
    mach.os_installed = false;
    mach.boot_mode = BootMode::REAL_HDD_BOOT;
    mach.primary_hdd_path = hdd_path;
    mach.primary_hdd_chs = "507,16,63";
    CaddyBindingRecord b;
    b.media_id = disk1.id;
    b.target_drive = "A";
    b.slot_order = 1;
    ASSERT_TRUE(KioskDatabase::GetInstance().InsertMachineWithBindings(mach, {b}));

    KioskManager& mgr = KioskManager::GetInstance();
    mgr.SetKioskModeActive(true); // The hooks act in kiosk mode only
    mgr.Initialize("", "");
    ASSERT_TRUE(mgr.RequestLaunchMachine(mach.id));
    std::string init_conf;
    ASSERT_TRUE(mgr.SynthesizeAndPrepareLaunch(init_conf));

    Section_line* autoexec = static_cast<Section_line*>(control->GetSection("autoexec"));
    ASSERT_NE(nullptr, autoexec);
    const std::string saved = autoexec->data;

    // The session's own first DOS kernel boot (no guest booted yet) keeps the launch autoexec.
    autoexec->data = "STALE LAUNCH AUTOEXEC\n";
    EXPECT_FALSE(Kiosk_OnDosKernelBoot());
    EXPECT_EQ("STALE LAUNCH AUTOEXEC\n", autoexec->data);

    // A guest booted, then reset through the POST: nothing is in A: (the test mounts no
    // image), so the rebuilt autoexec boots C: and the machine is marked installed.
    Kiosk_NoteGuestOsBoot();
    EXPECT_TRUE(Kiosk_OnDosKernelBoot());
    EXPECT_EQ(std::string::npos, autoexec->data.find("BOOT -l a"));
    EXPECT_NE(std::string::npos, autoexec->data.find("BOOT -l c"));
    MachineRecord after;
    ASSERT_TRUE(KioskDatabase::GetInstance().GetMachine(mach.id, after));
    EXPECT_TRUE(after.os_installed);

    // Once per guest boot: a second kernel boot without a guest boot in between is left alone.
    autoexec->data = "STALE LAUNCH AUTOEXEC\n";
    EXPECT_FALSE(Kiosk_OnDosKernelBoot());
    EXPECT_EQ("STALE LAUNCH AUTOEXEC\n", autoexec->data);

    autoexec->data = saved;
    mgr.Shutdown();
    KioskDatabase::GetInstance().Close();
    KioskTestRemove(hdd_path.c_str());
}

// Part 24 (§9.2): a Windows 95 CD boots through an El Torito floppy image the media bridge does
// not report (A: reads as empty and cannot be ejected), so with the CD still in D: and the OS not
// yet marked installed every reboot, Setup's final restart included, booted the CD and started
// Setup over. Once the hard disk holds an installed DOS/Windows (IO.SYS, KERNEL.SYS or
// IBMBIO.COM in its root), a CD left in D: boots C: instead, as a PC set to boot its disk does.
TEST(KioskRebootTest, CdInstallerRebootBootsTheHddOnceItHoldsAnOs) {
    ASSERT_TRUE(KioskDatabase::GetInstance().Open(":memory:"));
    const std::string hdd_path = KioskHost::GetSessionDispatchImagePath() + ".cd_install_hdd.img";
    auto write_hdd = [&](const char* os_file) {
        std::vector<DispatchFileEntry> files;
        if (os_file != nullptr) {
            DispatchFileEntry io;
            io.filename_8_3 = os_file;
            io.data.assign(64, 0x90);
            files.push_back(io);
        }
        std::vector<uint8_t> img;
        if (!BootInjector::GetInstance().BuildFat12ImageInMemory(files, img)) return false;
        img[510] = 0x55;
        img[511] = 0xAA;
        KioskTestOfstream ofs(hdd_path.c_str(), std::ios::binary | std::ios::trunc);
        ofs.write(reinterpret_cast<const char*>(img.data()), static_cast<std::streamsize>(img.size()));
        return ofs.good();
    };
    ASSERT_TRUE(write_hdd(nullptr));

    MediaPoolRecord cd;
    cd.id = "med-win95-cd";
    cd.file_path = "win95osr2.iso";
    cd.media_type = "CDROM_ISO";
    cd.label_title = "Windows 95";
    ASSERT_TRUE(KioskDatabase::GetInstance().InsertMedia(cd));
    MachineRecord mach;
    mach.id = "mach-cd-install-reboot";
    mach.display_name = "CD Install Rig";
    mach.archetype_id = KioskArchetypes::PENTIUM_3DFX;
    mach.archetype_tier = 5;
    mach.os_id = "WIN95_OSR2";
    mach.os_installed = false;
    mach.boot_mode = BootMode::REAL_HDD_BOOT;
    mach.primary_hdd_path = hdd_path;
    mach.primary_hdd_chs = "2080,16,63";
    CaddyBindingRecord b;
    b.media_id = cd.id;
    b.target_drive = "D";
    b.slot_order = 1;
    ASSERT_TRUE(KioskDatabase::GetInstance().InsertMachineWithBindings(mach, {b}));

    KioskManager& mgr = KioskManager::GetInstance();
    mgr.SetKioskModeActive(true);
    mgr.Initialize("", "");
    ASSERT_TRUE(mgr.RequestLaunchMachine(mach.id));
    std::string init_conf;
    ASSERT_TRUE(mgr.SynthesizeAndPrepareLaunch(init_conf));

    // Mid-install (partitioned, no OS files yet): the CD in D: keeps booting the installer
    std::string mid;
    ASSERT_TRUE(mgr.BuildInSessionRebootAutoexec(mid, "", "", cd.file_path, ""));
    EXPECT_EQ(std::string::npos, mid.find("BOOT -l c"));
    MachineRecord state;
    ASSERT_TRUE(KioskDatabase::GetInstance().GetMachine(mach.id, state));
    EXPECT_FALSE(state.os_installed);

    // All media ejected on a disk with only a boot signature: this reboot tries C:, but nothing
    // shows an installed OS, so the next launch must still offer the installer
    std::string ejected;
    ASSERT_TRUE(mgr.BuildInSessionRebootAutoexec(ejected, "", "", "", ""));
    EXPECT_NE(std::string::npos, ejected.find("BOOT -l c"));
    ASSERT_TRUE(KioskDatabase::GetInstance().GetMachine(mach.id, state));
    EXPECT_FALSE(state.os_installed);

    // Setup has put the OS on C: and restarts with the CD still in D: -> boot C:, mark installed.
    // NTLDR (Windows NT/2000 on FAT) counts as well as the DOS system files (PR #32 review).
    ASSERT_TRUE(write_hdd("NTLDR"));
    std::string fin;
    ASSERT_TRUE(mgr.BuildInSessionRebootAutoexec(fin, "", "", cd.file_path, ""));
    EXPECT_NE(std::string::npos, fin.find("BOOT -l c"));
    EXPECT_EQ(std::string::npos, fin.find("BOOT -el-torito"));
    EXPECT_EQ(std::string::npos, fin.find("-bootcd"));
    EXPECT_NE(std::string::npos, fin.find("IMGMOUNT D")); // The CD stays available to Windows
    // The session began as an installer boot, so it had no dispatch floppy: an empty B: made a
    // hooked AUTOEXEC.BAT stop at "General failure reading drive B". Booting C: brings the idle
    // dispatch floppy (KIOSKEXT.COM only).
    EXPECT_NE(std::string::npos, fin.find("IMGMOUNT 1 \""));
    EXPECT_FALSE(mgr.GetActiveDispatchImagePath().empty());
    ASSERT_TRUE(KioskDatabase::GetInstance().GetMachine(mach.id, state));
    EXPECT_TRUE(state.os_installed);

    mgr.Shutdown();
    KioskDatabase::GetInstance().Close();
    KioskTestRemove(hdd_path.c_str());
}

TEST(KioskRebootTest, InSessionRebootRespectsEjectedInstallerFloppyAndMarksOsInstalled) {
    ASSERT_TRUE(KioskDatabase::GetInstance().Open(":memory:"));

    std::string temp_dir = "/tmp/";
#if defined(_WIN32)
    if (const char* td = std::getenv("TEMP")) {
        temp_dir = td;
        if (!temp_dir.empty() && temp_dir.back() != '\\' && temp_dir.back() != '/') temp_dir += '\\';
    }
#endif
    const std::string hdd_path = temp_dir + "kiosk_test_reboot_hdd.img";
    ASSERT_TRUE(KioskTestWriteInstalledDosDisk(hdd_path));

    MediaPoolRecord disk1;
    disk1.id = "med-reboot-d1";
    disk1.file_path = "dos622_disk1.img";
    disk1.media_type = "FLOPPY_35_1440K";
    disk1.label_title = "MS-DOS 6.22 Disk 1";
    ASSERT_TRUE(KioskDatabase::GetInstance().InsertMedia(disk1));

    MachineRecord mach;
    mach.id = "mach-reboot-test";
    mach.display_name = "DOS Install Reboot Rig";
    mach.archetype_id = KioskArchetypes::DX2_486;
    mach.archetype_tier = 4;
    mach.os_id = "MSDOS_622";
    mach.os_installed = false;
    mach.boot_mode = BootMode::REAL_HDD_BOOT;
    mach.primary_hdd_path = hdd_path;
    mach.primary_hdd_chs = "507,16,63";
    std::vector<CaddyBindingRecord> bindings;
    CaddyBindingRecord b;
    b.media_id = disk1.id;
    b.target_drive = "A";
    b.slot_order = 1;
    bindings.push_back(b);
    ASSERT_TRUE(KioskDatabase::GetInstance().InsertMachineWithBindings(mach, bindings));

    KioskManager& mgr = KioskManager::GetInstance();
    mgr.Initialize("", "");
    ASSERT_TRUE(mgr.RequestLaunchMachine(mach.id));
    std::string init_conf;
    ASSERT_TRUE(mgr.SynthesizeAndPrepareLaunch(init_conf));
    EXPECT_NE(init_conf.find("BOOT -l a"), std::string::npos);

    // 1. Mid-install reboot with Disk 1 still in Drive A: -> keeps booting A:
    std::string mid_reboot;
    ASSERT_TRUE(mgr.BuildInSessionRebootAutoexec(mid_reboot, disk1.file_path, "", "", ""));
    EXPECT_NE(mid_reboot.find("IMGMOUNT 0"), std::string::npos);
    EXPECT_NE(mid_reboot.find("BOOT -l a"), std::string::npos);
    MachineRecord mid_state;
    ASSERT_TRUE(KioskDatabase::GetInstance().GetMachine(mach.id, mid_state));
    EXPECT_FALSE(mid_state.os_installed);

    // 2. Post-install reboot after ejecting Drive A: -> omits IMGMOUNT 0, boots C:, and marks os_installed=true
    std::string post_reboot;
    ASSERT_TRUE(mgr.BuildInSessionRebootAutoexec(post_reboot, "", "", "", ""));
    EXPECT_EQ(post_reboot.find("IMGMOUNT 0"), std::string::npos);
    EXPECT_EQ(post_reboot.find("BOOT -l a"), std::string::npos);
    EXPECT_NE(post_reboot.find("BOOT -l c"), std::string::npos);
    EXPECT_EQ(mid_reboot.find("IMGMOUNT 1 \""), std::string::npos); // Installer boots: B: stays free
    EXPECT_NE(post_reboot.find("IMGMOUNT 1 \""), std::string::npos); // Part 24: idle dispatch floppy on B:

    // Part 24 (§9.1): the rebuilt body goes straight into the shell, not through the config
    // parser that drops '#' comments, so a comment line printed 'Bad command or filename - "#"'.
    for (const std::string* body : {&mid_reboot, &post_reboot}) {
        size_t pos = 0;
        while (pos < body->size()) {
            size_t end = body->find('\n', pos);
            if (end == std::string::npos) end = body->size();
            const std::string line = body->substr(pos, end - pos);
            const size_t first = line.find_first_not_of(" \t\r");
            EXPECT_TRUE(first == std::string::npos || line[first] != '#') << line;
            pos = end + 1;
        }
    }

    MachineRecord post_state;
    ASSERT_TRUE(KioskDatabase::GetInstance().GetMachine(mach.id, post_state));
    EXPECT_TRUE(post_state.os_installed);

    mgr.Shutdown();
    KioskDatabase::GetInstance().Close();
    KioskTestRemove(hdd_path.c_str());
}

TEST(KioskMediaGroupTest, DerivesGroupPersistsAndFormatsDisplayName) {
    EXPECT_EQ(DiskCaddyView::DeriveDefaultMediaGroup("C:\\Retro\\MS-DOS 6.22\\Disk1.img"), "MS-DOS 6.22");
    EXPECT_EQ(DiskCaddyView::DeriveDefaultMediaGroup("/roms/Windows 3.1/Disk2.ima"), "Windows 3.1");
    EXPECT_EQ(DiskCaddyView::DeriveDefaultMediaGroup("C:\\Users\\test\\Downloads\\Disk1.img"), "");
    EXPECT_EQ(DiskCaddyView::DeriveDefaultMediaGroup("Disk1.img"), "");

    ASSERT_TRUE(KioskDatabase::GetInstance().Open(":memory:"));

    MediaPoolRecord m;
    m.id = "med-grp-dos1";
    m.file_path = "C:\\Retro\\MS-DOS 6.22\\Disk1.img";
    m.media_type = "FLOPPY_35_1440K";
    m.label_title = "Disk1";
    m.label_subtitle = "Bootable Setup Disk 1 of 3";
    m.media_group = "MS-DOS 6.22";
    ASSERT_TRUE(KioskDatabase::GetInstance().InsertMedia(m));

    MediaPoolRecord loaded;
    ASSERT_TRUE(KioskDatabase::GetInstance().GetMedia(m.id, loaded));
    EXPECT_EQ(loaded.media_group, "MS-DOS 6.22");
    EXPECT_EQ(loaded.label_subtitle, "Bootable Setup Disk 1 of 3");
    EXPECT_EQ(DiskCaddyView::FormatMediaDisplayName(loaded), "[MS-DOS 6.22] Disk1");

    loaded.media_group = "MS-DOS 6.22 OEM";
    loaded.label_title = "Disk 1 - Setup";
    ASSERT_TRUE(KioskDatabase::GetInstance().UpdateMedia(loaded));

    MediaPoolRecord updated;
    ASSERT_TRUE(KioskDatabase::GetInstance().GetMedia(m.id, updated));
    EXPECT_EQ(updated.media_group, "MS-DOS 6.22 OEM");
    EXPECT_EQ(DiskCaddyView::FormatMediaDisplayName(updated), "[MS-DOS 6.22 OEM] Disk 1 - Setup");

    // Add second disk in same group + third ungrouped disk, then test RenameMediaGroup & AssignMediaGroupBatch
    MediaPoolRecord m2 = m;
    m2.id = "med-grp-dos2";
    m2.file_path = "C:\\Retro\\MS-DOS 6.22\\Disk2.img";
    m2.label_title = "Disk2";
    m2.media_group = "MS-DOS 6.22 OEM";
    ASSERT_TRUE(KioskDatabase::GetInstance().InsertMedia(m2));

    MediaPoolRecord m3 = m;
    m3.id = "med-grp-wp1";
    m3.file_path = "C:\\Retro\\WordPerfect51\\Disk1.img";
    m3.label_title = "Disk1";
    m3.media_group.clear();
    ASSERT_TRUE(KioskDatabase::GetInstance().InsertMedia(m3));

    ASSERT_TRUE(KioskDatabase::GetInstance().RenameMediaGroup("MS-DOS 6.22 OEM", "MS-DOS 6.22"));
    MediaPoolRecord r1, r2, r3;
    ASSERT_TRUE(KioskDatabase::GetInstance().GetMedia(m.id, r1));
    ASSERT_TRUE(KioskDatabase::GetInstance().GetMedia(m2.id, r2));
    ASSERT_TRUE(KioskDatabase::GetInstance().GetMedia(m3.id, r3));
    EXPECT_EQ(r1.media_group, "MS-DOS 6.22");
    EXPECT_EQ(r2.media_group, "MS-DOS 6.22");
    EXPECT_EQ(r3.media_group, "");

    std::vector<std::string> batch_ids;
    batch_ids.push_back(m3.id);
    ASSERT_TRUE(KioskDatabase::GetInstance().AssignMediaGroupBatch(batch_ids, "WordPerfect51"));
    ASSERT_TRUE(KioskDatabase::GetInstance().GetMedia(m3.id, r3));
    EXPECT_EQ(r3.media_group, "WordPerfect51");

    KioskDatabase::GetInstance().Close();
}

// ----------------------------------------------------------------------------
// Phase 8: Dual-Target Host Layer & Cross-Platform Removable Storage Bridge
// ----------------------------------------------------------------------------

TEST(KioskPhase8Test, HostDataRootAndSubdirectoryCreation) {
#if defined(_WIN32)
    const char* tmp_env = std::getenv("TEMP");
    const std::string base_tmp = (tmp_env && tmp_env[0] != '\0') ? std::string(tmp_env) : ".";
#else
    const std::string base_tmp = "/tmp";
#endif
    const std::string root = KioskHost::JoinPath(base_tmp, "dosbox_kiosk_p8_host_test");
    ASSERT_TRUE(KioskHost::EnsureDataDirectories(root));

    EXPECT_EQ(KioskHost::GetDefaultDatabasePath(root), KioskHost::JoinPath(root, "catalog.db"));
    EXPECT_EQ(KioskHost::GetDefaultMapperPath(root),
              KioskHost::JoinPath(KioskHost::JoinPath(root, "config"), "kiosk_mapper.map"));
    EXPECT_EQ(KioskHost::GetDefaultBaseConfPath(root),
              KioskHost::JoinPath(KioskHost::JoinPath(root, "config"), "kiosk_base.conf"));

    // Verify subdirectories actually exist by creating a probe file inside config/ and cache/icons/
    const std::string probe1 = KioskHost::JoinPath(KioskHost::GetConfigDir(root), "probe.tmp");
    const std::string probe2 = KioskHost::JoinPath(KioskHost::GetIconCacheDir(root), "probe.tmp");
    {
        KioskTestOfstream f1(probe1.c_str(), std::ios::binary);
        ASSERT_TRUE(f1.is_open());
        f1 << "ok";
    }
    {
        KioskTestOfstream f2(probe2.c_str(), std::ios::binary);
        ASSERT_TRUE(f2.is_open());
        f2 << "ok";
    }
    KioskTestRemove(probe1.c_str());
    KioskTestRemove(probe2.c_str());
}

TEST(KioskPhase8Test, HostProfileDetectionAndSystemdNoOp) {
    const KioskHostProfile profile = KioskHost::DetectHostProfile();
#if defined(_WIN32)
    EXPECT_EQ(profile, KioskHostProfile::DESKTOP_BIG_PICTURE);
    EXPECT_FALSE(KioskHost::IsSystemdSupportCompiled());
#endif
    EXPECT_NE(KioskHost::GetHostProfileDisplayName(profile), nullptr);
    // Must be safe no-ops without libsystemd
    KioskHost::NotifySystemdReady();
    KioskHost::PingSystemdWatchdog(0);
    KioskHost::NotifySystemdStopping();
}

TEST(KioskPhase8Test, UsbBridgeExtensionAndArchiveClassification) {
    EXPECT_TRUE(KioskUsbBridge::IsSupportedDiskImageExtension("disk1.img"));
    EXPECT_TRUE(KioskUsbBridge::IsSupportedDiskImageExtension("DISK2.IMA"));
    EXPECT_TRUE(KioskUsbBridge::IsSupportedDiskImageExtension("boot.vfd"));
    EXPECT_TRUE(KioskUsbBridge::IsSupportedDiskImageExtension("game.ISO"));
    EXPECT_TRUE(KioskUsbBridge::IsSupportedDiskImageExtension("audio.cue"));
    EXPECT_FALSE(KioskUsbBridge::IsSupportedDiskImageExtension("readme.txt"));
    EXPECT_FALSE(KioskUsbBridge::IsSupportedDiskImageExtension("doom.exe"));

    bool is_gog = false;
    EXPECT_TRUE(KioskUsbBridge::IsImportableArchiveFilename("setup_doom_2.0.exe", &is_gog));
    EXPECT_TRUE(is_gog);

    is_gog = true;
    EXPECT_TRUE(KioskUsbBridge::IsImportableArchiveFilename("Indiana_Jones.zip", &is_gog));
    EXPECT_FALSE(is_gog);

    EXPECT_FALSE(KioskUsbBridge::IsImportableArchiveFilename("dosbox.exe", &is_gog));
    EXPECT_FALSE(KioskUsbBridge::IsImportableArchiveFilename("notes.txt", &is_gog));
}

TEST(KioskPhase8Test, UsbBridgeMountScanThreeLevelsAndRemovePurge) {
    ASSERT_TRUE(KioskDatabase::GetInstance().Open(":memory:"));
    KioskUsbBridge& bridge = KioskUsbBridge::GetInstance();
    ASSERT_TRUE(bridge.Initialize("", false));

    // Seed a permanent non-USB media entry to verify removal never touches it
    MediaPoolRecord perm;
    perm.id = "perm-floppy-1";
    perm.file_path = "C:\\Permanent\\disk1.img";
    perm.media_type = "FLOPPY_35_1440K";
    perm.physical_style = "BEIGE_35";
    perm.label_title = "Permanent Disk";
    perm.is_removable_usb = false;
    ASSERT_TRUE(KioskDatabase::GetInstance().InsertMedia(perm));

    // Build a temporary simulated USB mount tree with depths 0..4
#if defined(_WIN32)
    const char* tmp_env = std::getenv("TEMP");
    const std::string base_tmp = (tmp_env && tmp_env[0] != '\0') ? std::string(tmp_env) : ".";
#else
    const std::string base_tmp = "/tmp";
#endif
    const std::string usb_root = KioskHost::JoinPath(base_tmp, "dosbox_kiosk_p8_usb_sim");
    const std::string d1 = KioskHost::JoinPath(usb_root, "L1");
    const std::string d2 = KioskHost::JoinPath(d1, "L2");
    const std::string d3 = KioskHost::JoinPath(d2, "L3");
    const std::string d4 = KioskHost::JoinPath(d3, "L4");
    const std::string docs = KioskHost::JoinPath(usb_root, "DOCUMENTS");
    ASSERT_TRUE(KioskHost::EnsureDirectoryRecursive(d4));
    ASSERT_TRUE(KioskHost::EnsureDirectoryRecursive(docs));

    // Create a valid 1.44MB floppy image at depth 0 and depth 3, plus a depth 4 image that must be skipped
    std::vector<uint8_t> floppy_144(1474560, 0);
    const std::string img_d0 = KioskHost::JoinPath(usb_root, "boot_d0.img");
    const std::string img_d3 = KioskHost::JoinPath(d3, "deep_d3.img");
    const std::string img_d4 = KioskHost::JoinPath(d4, "too_deep_d4.img");
    const std::string zip_d1 = KioskHost::JoinPath(d1, "steam_game.zip");
    const std::string gog_d2 = KioskHost::JoinPath(d2, "setup_eob_1.0.exe");

    auto write_bytes = [](const std::string& p, const uint8_t* data, size_t sz) {
        KioskTestOfstream f(p.c_str(), std::ios::binary | std::ios::trunc);
        if (f.is_open() && sz > 0) {
            f.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(sz));
        }
    };
    write_bytes(img_d0, floppy_144.data(), floppy_144.size());
    write_bytes(img_d3, floppy_144.data(), floppy_144.size());
    write_bytes(img_d4, floppy_144.data(), floppy_144.size());
    const uint8_t dummy_zip[4] = { 'P', 'K', 3, 4 };
    write_bytes(zip_d1, dummy_zip, sizeof(dummy_zip));
    const uint8_t dummy_mz[2] = { 'M', 'Z' };
    write_bytes(gog_d2, dummy_mz, sizeof(dummy_mz));

    // 1. Mount simulated USB volume
    ASSERT_TRUE(bridge.OnVolumeMounted(usb_root, "RETRO_USB", false));

    const std::vector<UsbVolumeInfo> vols = bridge.GetActiveVolumes();
    ASSERT_EQ(vols.size(), 1u);
    EXPECT_EQ(vols[0].volume_label, "RETRO_USB");
    EXPECT_EQ(vols[0].media_count, 2);   // depth 0 + depth 3 (depth 4 skipped)
    EXPECT_EQ(vols[0].archive_count, 2); // zip + setup_*.exe
    EXPECT_EQ(bridge.GetPreferredUsbDocumentsDir(), docs);

    const std::vector<MediaPoolRecord> usb_media = KioskDatabase::GetInstance().GetRemovableUsbMedia();
    ASSERT_EQ(usb_media.size(), 2u);
    EXPECT_EQ(usb_media[0].media_group, "USB: RETRO_USB");
    EXPECT_TRUE(usb_media[0].is_removable_usb);

    const std::vector<UsbArchiveCandidate> archives = bridge.GetDiscoveredArchives();
    ASSERT_EQ(archives.size(), 2u);

    // 2. Verify ConfigSynthesizer emits portable mapperfile & USB DOCUMENTS auto-mount on Drive E:
    MachineRecord m;
    m.id = "mach-usb-docs";
    m.display_name = "USB Docs Test";
    m.archetype_id = KioskArchetypes::DX_386;
    m.archetype_tier = 3;
    m.boot_mode = BootMode::INTEGRATED_DOS;
    m.primary_hdd_path = "C:\\Games\\Test";

    KioskConfigRecord cfg;
    ASSERT_TRUE(KioskDatabase::GetInstance().GetConfig(cfg));
    cfg.auto_mount_usb_docs = true;
    ASSERT_TRUE(KioskDatabase::GetInstance().UpdateConfig(cfg));
    KioskManager::GetInstance().ReloadConfig();

    // KioskManager gathers the host facts (config flag + bridge's DOCUMENTS dir) for the synthesizer
    const AutoexecInputs usb_inputs = KioskManager::GetInstance().BuildAutoexecInputs({});
    EXPECT_TRUE(usb_inputs.auto_mount_usb_docs);
    EXPECT_EQ(usb_inputs.usb_documents_dir, docs);
    const std::string synth_with_usb = ConfigSynthesizer::GetInstance().SynthesizeConfig(m, nullptr, {}, usb_inputs);
    EXPECT_NE(synth_with_usb.find(KioskHost::GetDefaultMapperPath()), std::string::npos);
    EXPECT_NE(synth_with_usb.find("MOUNT E \"" + KioskHost::GetEmulatorPath(docs) + "\""), std::string::npos);

    // When an optical E: binding already exists, USB DOCUMENTS must NOT shadow E:
    CaddyBindingRecord cd_e;
    cd_e.target_drive = "E";
    cd_e.slot_order = 1;
    cd_e.resolved_file_path = "C:\\Media\\disc2.iso";
    std::vector<CaddyBindingRecord> caddy_e;
    caddy_e.push_back(cd_e);
    const std::string synth_with_cd_e = ConfigSynthesizer::GetInstance().SynthesizeConfig(m, nullptr, caddy_e, usb_inputs);
    EXPECT_NE(synth_with_cd_e.find("IMGMOUNT E \"C:\\Media\\disc2.iso\""), std::string::npos);
    EXPECT_EQ(synth_with_cd_e.find("MOUNT E \"" + docs + "\""), std::string::npos);

    // BuildAutoexecInputs joins the DB's is_removable_usb with the bridge's mount containment
    MediaPoolRecord local_media;
    local_media.id = "media-p8-local";
    local_media.file_path = KioskHost::JoinPath(base_tmp, "p8_local_floppy.img");
    local_media.media_type = "FLOPPY_35_1440K";
    local_media.label_title = "Local Floppy";
    ASSERT_TRUE(KioskDatabase::GetInstance().InsertMedia(local_media));

    CaddyBindingRecord usb_inside;  // USB media at its real path inside the mount
    usb_inside.media_id = usb_media[0].id;
    usb_inside.target_drive = "A";
    usb_inside.resolved_file_path = usb_media[0].file_path;
    CaddyBindingRecord usb_escaped; // USB media id whose resolved path lies outside every mount
    usb_escaped.media_id = usb_media[1].id;
    usb_escaped.target_drive = "B";
    usb_escaped.resolved_file_path = KioskHost::JoinPath(base_tmp, "elsewhere.img");
    CaddyBindingRecord local_bind;  // Non-USB media outside any mount is never USB-filtered
    local_bind.media_id = local_media.id;
    local_bind.target_drive = "A";
    local_bind.resolved_file_path = local_media.file_path;

    CaddyBindingRecord purged_bind; // Media row gone (purged after the caddy copy): fail closed
    purged_bind.media_id = "media-p8-purged";
    purged_bind.target_drive = "B";
    purged_bind.resolved_file_path = KioskHost::JoinPath(base_tmp, "purged.img");

    const AutoexecInputs joined = KioskManager::GetInstance().BuildAutoexecInputs({usb_inside, usb_escaped, local_bind, purged_bind});
    EXPECT_TRUE(joined.usb_containment_checked);
    EXPECT_EQ(joined.escaped_usb_media_ids.count(usb_media[0].id), 0u);
    EXPECT_EQ(joined.escaped_usb_media_ids.count(usb_media[1].id), 1u);
    EXPECT_EQ(joined.escaped_usb_media_ids.count(local_media.id), 0u);
    EXPECT_EQ(joined.escaped_usb_media_ids.count(purged_bind.media_id), 1u);
    EXPECT_EQ(joined.escaped_usb_media_ids.size(), 2u);

    // Verify AUTOEXEC USB path safety rejects control chars, quotes, and '%' batch expansion
    EXPECT_TRUE(ConfigSynthesizer::IsSafeAutoexecMountPath("/run/media/kiosk/My USB Drive/DOCUMENTS"));
    EXPECT_TRUE(ConfigSynthesizer::IsSafeAutoexecMountPath("E:\\My Files\\DOCUMENTS"));
    EXPECT_FALSE(ConfigSynthesizer::IsSafeAutoexecMountPath(""));
    EXPECT_FALSE(ConfigSynthesizer::IsSafeAutoexecMountPath("/run/media/kiosk/USB\nDIR/DOCUMENTS"));
    EXPECT_FALSE(ConfigSynthesizer::IsSafeAutoexecMountPath("/run/media/kiosk/USB\rDIR/DOCUMENTS"));
    EXPECT_FALSE(ConfigSynthesizer::IsSafeAutoexecMountPath("/run/media/kiosk/USB\"DIR/DOCUMENTS"));
    EXPECT_FALSE(ConfigSynthesizer::IsSafeAutoexecMountPath("/run/media/kiosk/USB%1/DOCUMENTS"));
    EXPECT_FALSE(ConfigSynthesizer::IsSafeAutoexecMountPath(std::string("/run/media/kiosk/USB") + static_cast<char>(0x1A) + "/DOCUMENTS"));

    // 3. Remove simulated USB volume and verify DB purge preserves permanent media. A guest
    // drive backed by the volume is ejected through DriveManager (no UI involved) and the
    // disconnect notice goes to the thread-safe KioskNotices queue.
    // The removal runs on a worker thread, as live hotplug does: the eject is queued and only
    // happens on the main thread's next PollEventsNonBlocking().
    struct SwapCleanup {
        ~SwapCleanup() {
            if (!KioskMediaBridge::GetActiveDiskPath(0).empty()) KioskMediaBridge::EjectDriveMedia(0, false);
            KioskMediaBridge::DiscardEjectedMedia(); // The USB removal's eject shelved the image
            for (int i = 0; i < MAX_SWAPPABLE_DISKS; ++i) {
                if (diskSwap[i] != NULL) {
                    diskSwap[i]->Release();
                    diskSwap[i] = NULL;
                }
            }
        }
    } swap_cleanup;
    ASSERT_TRUE(KioskMediaBridge::AppendAndSwapDisk(0, KioskHost::GetEmulatorPath(img_d0), false, false));
    ASSERT_EQ(KioskHost::GetEmulatorPath(img_d0), KioskMediaBridge::GetActiveDiskPath(0));
    std::vector<KioskNotice> notices;
    KioskNotices::TakeAll(notices); // Drop the mount notices
    const uint64_t rev_before_removal = bridge.GetChangeRevision();
    bool removed = false;
    std::thread remover([&bridge, &usb_root, &removed]() { removed = bridge.OnVolumeRemoved(usb_root); });
    remover.join();
    ASSERT_TRUE(removed);
    EXPECT_EQ(KioskHost::GetEmulatorPath(img_d0), KioskMediaBridge::GetActiveDiskPath(0)); // Not ejected off-thread
    EXPECT_GT(bridge.GetChangeRevision(), rev_before_removal);
    // The eject itself must advance the revision again: an overlay that already saw the
    // removal's revision refreshes its drive list only on that second bump
    const uint64_t rev_before_eject = bridge.GetChangeRevision();
    bridge.PollEventsNonBlocking();
    EXPECT_TRUE(KioskMediaBridge::GetActiveDiskPath(0).empty());
    EXPECT_GT(bridge.GetChangeRevision(), rev_before_eject);
    ASSERT_TRUE(KioskNotices::TakeAll(notices));
    EXPECT_NE(std::string::npos, notices.back().message.find("RETRO_USB"));
    EXPECT_TRUE(bridge.GetActiveVolumes().empty());
    EXPECT_TRUE(bridge.GetDiscoveredArchives().empty());
    EXPECT_TRUE(KioskDatabase::GetInstance().GetRemovableUsbMedia().empty());

    MediaPoolRecord perm_check;
    ASSERT_TRUE(KioskDatabase::GetInstance().GetMedia(perm.id, perm_check));
    EXPECT_FALSE(perm_check.is_removable_usb);

    // 4. Test PurgeStaleRemovableUsbMedia() removes orphaned rows whose files no longer exist
    MediaPoolRecord stale_usb;
    stale_usb.id = "usb-stale-999";
    stale_usb.file_path = KioskHost::JoinPath(usb_root, "nonexistent_ghost.img");
    stale_usb.media_type = "FLOPPY_35_1440K";
    stale_usb.physical_style = "BLUE_35";
    stale_usb.label_title = "Ghost USB Disk";
    stale_usb.is_removable_usb = true;
    ASSERT_TRUE(KioskDatabase::GetInstance().InsertMedia(stale_usb));
    EXPECT_EQ(KioskDatabase::GetInstance().PurgeStaleRemovableUsbMedia(), 1);
    EXPECT_TRUE(KioskDatabase::GetInstance().GetRemovableUsbMedia().empty());
    ASSERT_TRUE(KioskDatabase::GetInstance().GetMedia(perm.id, perm_check));

    // Clean up temporary files
    KioskTestRemove(img_d0.c_str());
    KioskTestRemove(img_d3.c_str());
    KioskTestRemove(img_d4.c_str());
    KioskTestRemove(zip_d1.c_str());
    KioskTestRemove(gog_d2.c_str());
    bridge.Shutdown();
    KioskDatabase::GetInstance().Close();
}

// ============================================================================
// Phase 9: Shared journaled FAT layer (src/kiosk/fs/fat_volume.*)
// ============================================================================

namespace {

std::vector<uint8_t> TestReadWholeFile(const std::string& path) {
    KioskTestIfstream in(path.c_str(), std::ios::binary);
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

bool TestFileExists(const std::string& path) {
    KioskTestIfstream in(path.c_str(), std::ios::binary);
    return in.is_open();
}

std::vector<uint8_t> TestPatternBytes(size_t n, uint8_t seed) {
    std::vector<uint8_t> v(n);
    for (size_t i = 0; i < n; ++i) v[i] = static_cast<uint8_t>((i * 31U + seed) & 0xFFU);
    return v;
}

// FAT16 region of WriteSyntheticFat16HddImage(): LBA 64 .. 64 + 2 * 36 sectors
const size_t kSynthFat16FatOffset = 64U * 512U;
const size_t kSynthFat16FatBytes = 72U * 512U;
const size_t kSynthFat16RootOffset = (64U + 72U) * 512U;
const size_t kSynthFat16RootBytes = 16U * 512U;

// Disarms the commit fault hook even when an assertion aborts the test early
struct FatFaultInjectionGuard {
    ~FatFaultInjectionGuard() {
        KioskFileSectorDevice::SetCommitFaultInjection(-1);
        KioskFileSectorDevice::SetCommitInvalidateFault(false);
        KioskFileSectorDevice::SetRollbackFaultInjection(-1);
    }
};

uint16_t TestReadFat12Raw(const std::vector<uint8_t>& img, uint32_t cluster) {
    const size_t off = 512U + cluster + cluster / 2U; // FAT 1 starts at sector 1 on the 1.44MB floppy
    const uint16_t raw = static_cast<uint16_t>(img[off] | (static_cast<uint16_t>(img[off + 1]) << 8));
    return (cluster & 1U) ? static_cast<uint16_t>(raw >> 4) : static_cast<uint16_t>(raw & 0x0FFFU);
}

} // anonymous namespace

TEST(KioskFatVolumeTest, InterruptedCommitRollsBackToExactOriginalImage) {
    const std::string hdd = KioskHost::GetSessionDispatchImagePath() + ".fatjournal.img";
    const std::string journal = KioskFileSectorDevice::JournalPathFor(hdd);
    KioskTestRemove(journal.c_str());
    ASSERT_TRUE(WriteSyntheticFat16HddImage(hdd));
    const std::vector<uint8_t> original = TestReadWholeFile(hdd);
    FatFaultInjectionGuard guard;

    // Power cut after the journal is durable and 2 metadata sectors were applied
    KioskFileSectorDevice::SetCommitFaultInjection(2);
    EXPECT_FALSE(BootInjector::GetInstance().EnsureOneTimeAutoexecHook(hdd));
    EXPECT_TRUE(TestFileExists(journal));
    EXPECT_NE(original, TestReadWholeFile(hdd)); // Torn state on disk

    // Recovery restores every byte of metadata; only previously free clusters may differ
    bool rolled_back = false;
    ASSERT_TRUE(KioskFileSectorDevice::RecoverPendingJournal(hdd, &rolled_back));
    EXPECT_TRUE(rolled_back);
    EXPECT_FALSE(TestFileExists(journal));
    const std::vector<uint8_t> recovered = TestReadWholeFile(hdd);
    ASSERT_EQ(original.size(), recovered.size());
    EXPECT_TRUE(std::equal(original.begin(), original.begin() + kSynthFat16RootOffset + kSynthFat16RootBytes,
                           recovered.begin()));

    FatReadOnlyVfs vfs;
    ASSERT_TRUE(vfs.OpenImageFile(hdd));
    FatDirEntry e;
    EXPECT_FALSE(vfs.FindPath("C:\\AUTOEXEC.BAT", e));
    vfs.Close();

    // A clean retry succeeds and leaves no journal behind
    EXPECT_TRUE(BootInjector::GetInstance().EnsureOneTimeAutoexecHook(hdd));
    EXPECT_FALSE(TestFileExists(journal));
    ASSERT_TRUE(vfs.OpenImageFile(hdd));
    ASSERT_TRUE(vfs.FindPath("C:\\AUTOEXEC.BAT", e));
    std::vector<uint8_t> content;
    ASSERT_TRUE(vfs.ReadFile(e, content));
    EXPECT_EQ(BootInjector::GetAutoexecHookBlock(), std::string(content.begin(), content.end()));
    vfs.Close();
    KioskTestRemove(hdd.c_str());
}

TEST(KioskFatVolumeTest, ReadOnlyOpenRefusesPendingJournalAndTornJournalIsDiscarded) {
    const std::string hdd = KioskHost::GetSessionDispatchImagePath() + ".fatjournal2.img";
    const std::string journal = KioskFileSectorDevice::JournalPathFor(hdd);
    KioskTestRemove(journal.c_str());
    ASSERT_TRUE(WriteSyntheticFat16HddImage(hdd));
    const std::vector<uint8_t> original = TestReadWholeFile(hdd);

    FatFaultInjectionGuard guard;
    // Read-only opens never write: they refuse an image with a pending rollback
    KioskFileSectorDevice::SetCommitFaultInjection(0);
    EXPECT_FALSE(BootInjector::GetInstance().EnsureOneTimeAutoexecHook(hdd));
    ASSERT_TRUE(TestFileExists(journal));
    {
        FatReadOnlyVfs vfs;
        EXPECT_FALSE(vfs.OpenImageFile(hdd));
    }
    EXPECT_TRUE(TestFileExists(journal));
    // A writable open (as the launch path and writers do) rolls back first
    {
        KioskFatVolume vol;
        std::string err;
        ASSERT_TRUE(vol.OpenImageFile(hdd, true, &err)) << err;
        EXPECT_FALSE(vol.PathExists("C:\\AUTOEXEC.BAT"));
    }
    EXPECT_FALSE(TestFileExists(journal));

    // A truncated journal (crash while writing it) never touches the image
    const std::vector<uint8_t> before_torn = TestReadWholeFile(hdd);
    {
        KioskTestOfstream torn(journal.c_str(), std::ios::binary | std::ios::trunc);
        torn << "KSKJRNL1 truncated";
    }
    bool rolled_back = true;
    ASSERT_TRUE(KioskFileSectorDevice::RecoverPendingJournal(hdd, &rolled_back));
    EXPECT_FALSE(rolled_back);
    EXPECT_FALSE(TestFileExists(journal));
    EXPECT_EQ(before_torn, TestReadWholeFile(hdd));
    EXPECT_TRUE(std::equal(original.begin(), original.begin() + kSynthFat16RootOffset + kSynthFat16RootBytes,
                           before_torn.begin()));
    KioskTestRemove(hdd.c_str());
}

TEST(KioskFatVolumeTest, DiscardedTransactionLeavesMetadataUntouched) {
    const std::string hdd = KioskHost::GetSessionDispatchImagePath() + ".fatdiscard.img";
    ASSERT_TRUE(WriteSyntheticFat16HddImage(hdd));
    const std::vector<uint8_t> original = TestReadWholeFile(hdd);
    {
        KioskFatVolume vol;
        std::string err;
        ASSERT_TRUE(vol.OpenImageFile(hdd, /*writable=*/true, &err)) << err;
        uint32_t dir = 0;
        ASSERT_TRUE(vol.EnsureDirectoryPath("C:\\GAMES\\Long Named Game", true, dir, err)) << err;
        ASSERT_TRUE(vol.AddFile(dir, "PLAY.EXE", TestPatternBytes(5000, 7), true, err)) << err;
        EXPECT_TRUE(vol.HasPendingChanges());
        // Staged changes are visible through the same volume before commit
        EXPECT_TRUE(vol.PathExists("C:\\GAMES\\Long Named Game\\PLAY.EXE"));
        // Destroyed without Commit()
    }
    const std::vector<uint8_t> after = TestReadWholeFile(hdd);
    EXPECT_TRUE(std::equal(original.begin() + kSynthFat16FatOffset,
                           original.begin() + kSynthFat16RootOffset + kSynthFat16RootBytes,
                           after.begin() + kSynthFat16FatOffset));
    FatReadOnlyVfs vfs;
    ASSERT_TRUE(vfs.OpenImageFile(hdd));
    FatDirEntry e;
    EXPECT_FALSE(vfs.FindPath("C:\\GAMES", e));
    vfs.Close();
    KioskTestRemove(hdd.c_str());
}

TEST(KioskFatVolumeTest, Fat16WriterRoundTripsLfnDirectoryGrowthAndMirroredFats) {
    const std::string hdd = KioskHost::GetSessionDispatchImagePath() + ".fatwrite.img";
    ASSERT_TRUE(WriteSyntheticFat16HddImage(hdd));
    std::string err;
    {
        KioskFatVolume vol;
        ASSERT_TRUE(vol.OpenImageFile(hdd, true, &err)) << err;
        EXPECT_EQ(FilesystemType::FAT16, vol.GetFilesystemType());
        const uint64_t free_before = vol.ComputeFreeBytes();
        uint32_t dir = 0;
        ASSERT_TRUE(vol.EnsureDirectoryPath("\\GAMES\\Ultima Underworld", true, dir, err)) << err;
        // 40 files with long names force the 1-sector-per-cluster directory to grow
        for (int i = 0; i < 40; ++i) {
            const std::string name = "Level Data File " + std::to_string(i) + ".dat";
            ASSERT_TRUE(vol.AddFile(dir, name, TestPatternBytes(700 + i, static_cast<uint8_t>(i)), true, err)) << err;
        }
        ASSERT_TRUE(vol.AddFile(dir, "UW.EXE", TestPatternBytes(3000, 99), true, err)) << err;
        EXPECT_FALSE(vol.AddFile(dir, "uw.exe", TestPatternBytes(10, 1), true, err)); // Duplicate
        EXPECT_LT(vol.ComputeFreeBytes(), free_before);
        ASSERT_TRUE(vol.Commit(&err)) << err;
        EXPECT_FALSE(vol.HasPendingChanges());
    }
    EXPECT_FALSE(TestFileExists(KioskFileSectorDevice::JournalPathFor(hdd)));

    const std::vector<uint8_t> img = TestReadWholeFile(hdd);
    // Both FAT copies were written identically (mirroring enabled)
    const size_t half = kSynthFat16FatBytes / 2U;
    const std::vector<uint8_t> fat0(img.begin() + kSynthFat16FatOffset, img.begin() + kSynthFat16FatOffset + half);
    const std::vector<uint8_t> fat1(img.begin() + kSynthFat16FatOffset + half,
                                    img.begin() + kSynthFat16FatOffset + 2U * half);
    // FAT 1 of the synthetic image started blank, so compare only the entries written now
    // Every entry written now must appear in both copies; require that plenty were checked.
    size_t mirrored = 0;
    for (size_t off = 2U * 2U; off < half; off += 2U) {
        if (fat1[off] != 0 || fat1[off + 1] != 0) {
            ASSERT_EQ(fat0[off], fat1[off]) << off;
            ASSERT_EQ(fat0[off + 1], fat1[off + 1]) << off;
            ++mirrored;
        }
    }
    EXPECT_GE(mirrored, 50U);

    FatReadOnlyVfs vfs;
    ASSERT_TRUE(vfs.OpenImageFile(hdd));
    FatDirEntry d;
    ASSERT_TRUE(vfs.FindPath("C:\\GAMES\\Ultima Underworld", d));
    EXPECT_TRUE(d.is_directory);
    EXPECT_EQ("Ultima Underworld", d.name);
    std::vector<FatDirEntry> listing;
    ASSERT_TRUE(vfs.ListDirectory(&d, listing));
    EXPECT_EQ(41U, listing.size());
    for (int i = 0; i < 40; i += 13) {
        FatDirEntry f;
        ASSERT_TRUE(vfs.FindPath("C:\\GAMES\\Ultima Underworld\\Level Data File " + std::to_string(i) + ".dat", f));
        std::vector<uint8_t> bytes;
        ASSERT_TRUE(vfs.ReadFile(f, bytes));
        EXPECT_EQ(TestPatternBytes(700 + i, static_cast<uint8_t>(i)), bytes);
    }
    FatDirEntry exe;
    ASSERT_TRUE(vfs.FindPath("\\GAMES\\ULTIMAUN\\UW.EXE", exe));
    std::vector<uint8_t> exe_bytes;
    ASSERT_TRUE(vfs.ReadFile(exe, exe_bytes));
    EXPECT_EQ(TestPatternBytes(3000, 99), exe_bytes);
    vfs.Close();
    KioskTestRemove(hdd.c_str());
}

TEST(KioskFatVolumeTest, Fat12EntriesStraddlingSectorBoundaryRoundTrip) {
    // Cluster 341 is the first FAT12 entry whose 12 bits straddle FAT sectors 0 and 1
    std::vector<uint8_t> img;
    ASSERT_TRUE(BootInjector::GetInstance().BuildFat12ImageInMemory({}, img));
    const std::vector<uint8_t> payload = TestPatternBytes(800U * 512U + 123U, 5);
    {
        KioskMemorySectorDevice dev(img, KioskMemorySectorDevice::kWritable);
        KioskFatVolume vol;
        std::string err;
        ASSERT_TRUE(vol.Mount(&dev, &err)) << err;
        ASSERT_EQ(FilesystemType::FAT12, vol.GetFilesystemType());
        ASSERT_TRUE(vol.AddFile(KioskFatVolume::kRootDir, "BIG.DAT", payload, false, err)) << err;
        ASSERT_TRUE(vol.Commit(&err)) << err;
    }
    std::vector<uint8_t> back;
    ASSERT_TRUE(BootInjector::GetInstance().ReadFileFromFat12Image(img, "BIG.DAT", back));
    EXPECT_EQ(payload, back);
    // Independent raw decode of the straddling entries (odd 341 at byte 511, even 682 at byte 1023)
    EXPECT_EQ(342U, TestReadFat12Raw(img, 341));
    EXPECT_EQ(683U, TestReadFat12Raw(img, 682));
    EXPECT_EQ(0x0FFFU, TestReadFat12Raw(img, 802)); // Last of 801 clusters (2..802)

    // Rewriting in place shrinks the chain and frees the tail
    {
        KioskMemorySectorDevice dev(img, KioskMemorySectorDevice::kWritable);
        KioskFatVolume vol;
        std::string err;
        ASSERT_TRUE(vol.Mount(&dev, &err)) << err;
        const uint64_t free_before = vol.ComputeFreeBytes();
        ASSERT_TRUE(vol.WriteFileReplacing(KioskFatVolume::kRootDir, "BIG.DAT", TestPatternBytes(600, 9), err)) << err;
        ASSERT_TRUE(vol.Commit(&err)) << err;
        KioskFatVolume reread;
        ASSERT_TRUE(reread.Mount(&dev, &err));
        EXPECT_EQ(free_before + 799U * 512U, reread.ComputeFreeBytes());
    }
    ASSERT_TRUE(BootInjector::GetInstance().ReadFileFromFat12Image(img, "BIG.DAT", back));
    EXPECT_EQ(TestPatternBytes(600, 9), back);
}

TEST(KioskFatVolumeTest, Fat32FsInfoFreeCountTracksAllocations) {
    // Minimal FAT32 superfloppy: 32 reserved sectors (FSInfo at 1), 1 FAT of 8 sectors, root cluster 2
    const uint32_t total = 32U + 8U + 600U;
    std::vector<uint8_t> img(static_cast<size_t>(total) * 512U, 0);
    uint8_t* vbr = img.data();
    vbr[0] = 0xEB; vbr[1] = 0x58; vbr[2] = 0x90;
    TestWriteLe16(vbr + 11, 512);
    vbr[13] = 1;
    TestWriteLe16(vbr + 14, 32);
    vbr[16] = 1;
    TestWriteLe32(vbr + 32, total);
    TestWriteLe32(vbr + 36, 8);
    TestWriteLe32(vbr + 44, 2);
    TestWriteLe16(vbr + 48, 1);
    vbr[510] = 0x55; vbr[511] = 0xAA;
    uint8_t* fsi = img.data() + 512U;
    TestWriteLe32(fsi, 0x41615252U);
    TestWriteLe32(fsi + 484, 0x61417272U);
    TestWriteLe32(fsi + 488, 599U); // 600 clusters, root uses 1
    TestWriteLe32(fsi + 492, 3U);
    fsi[510] = 0x55; fsi[511] = 0xAA;
    uint8_t* fat = img.data() + 32U * 512U;
    TestWriteLe32(fat + 0, 0x0FFFFFF8U);
    TestWriteLe32(fat + 4, 0x0FFFFFFFU);
    TestWriteLe32(fat + 8, 0x0FFFFFFFU);

    {
        KioskMemorySectorDevice dev(img, KioskMemorySectorDevice::kWritable);
        KioskFatVolume vol;
        std::string err;
        ASSERT_TRUE(vol.Mount(&dev, &err)) << err;
        ASSERT_EQ(FilesystemType::FAT32, vol.GetFilesystemType());
        ASSERT_TRUE(vol.AddFile(KioskFatVolume::kRootDir, "FIVE.BIN", TestPatternBytes(5U * 512U, 1), false, err)) << err;
        ASSERT_TRUE(vol.Commit(&err)) << err;
    }
    uint32_t free_count = static_cast<uint32_t>(fsi[488]) | (static_cast<uint32_t>(fsi[489]) << 8) |
                          (static_cast<uint32_t>(fsi[490]) << 16) | (static_cast<uint32_t>(fsi[491]) << 24);
    EXPECT_EQ(594U, free_count);
}

TEST(KioskFatVolumeTest, PartitionSelectionPrefersActiveFatEntry) {
    // Two FAT16 partitions: entry 0 inactive, entry 1 active -> the active one wins
    const uint32_t part_secs = 9000;
    std::vector<uint8_t> single;
    const std::string tmp = KioskHost::GetSessionDispatchImagePath() + ".fatsel.img";
    ASSERT_TRUE(WriteSyntheticFat16HddImage(tmp));
    single = TestReadWholeFile(tmp);
    KioskTestRemove(tmp.c_str());

    const uint32_t second_lba = 63U + part_secs;
    std::vector<uint8_t> img(static_cast<size_t>(second_lba + part_secs) * 512U, 0);
    std::copy(single.begin(), single.end(), img.begin());
    std::copy(single.begin() + 63U * 512U, single.end(), img.begin() + static_cast<size_t>(second_lba) * 512U);
    uint8_t* p0 = img.data() + 0x1BE;
    p0[0] = 0x00; // first entry no longer active
    uint8_t* p1 = img.data() + 0x1BE + 16;
    p1[0] = 0x80;
    p1[4] = 0x06;
    TestWriteLe32(p1 + 8, second_lba);
    TestWriteLe32(p1 + 12, part_secs);

    KioskMemorySectorDevice dev(img);
    uint32_t lba = 0;
    uint32_t count = 0;
    ASSERT_TRUE(KioskFatVolume::SelectPartition(dev, true, lba, count));
    EXPECT_EQ(second_lba, lba);

    // A FAT-typed partition whose boot sector is inconsistent rejects the disk
    TestWriteLe16(img.data() + static_cast<size_t>(second_lba) * 512U + 19, 0);
    TestWriteLe32(img.data() + static_cast<size_t>(second_lba) * 512U + 32, part_secs + 50U);
    EXPECT_FALSE(KioskFatVolume::SelectPartition(dev, true, lba, count));
}

TEST(KioskFatVolumeTest, HostAutoexecRewriteReplacesViaTempFile) {
    const std::string path = KioskHost::GetSessionDispatchImagePath() + ".host_autoexec.bat";
    {
        KioskTestOfstream out(path.c_str(), std::ios::binary | std::ios::trunc);
        out << "@ECHO OFF\r\nPATH C:\\DOS\r\n";
    }
    ASSERT_TRUE(BootInjector::GetInstance().EnsureOneTimeAutoexecHook(path));
    EXPECT_FALSE(TestFileExists(path + ".kiosk-tmp"));
    const std::vector<uint8_t> bytes = TestReadWholeFile(path);
    const std::string text(bytes.begin(), bytes.end());
    EXPECT_EQ(0U, text.find("@ECHO OFF\r\nPATH C:\\DOS\r\n"));
    EXPECT_NE(std::string::npos, text.find("IF EXIST B:\\KIOSKGO.BAT CALL B:\\KIOSKGO.BAT"));
    KioskTestRemove(path.c_str());
}

TEST(KioskFatVolumeTest, StaleJournalForReplacedImageIsQuarantinedNotApplied) {
    const std::string hdd = KioskHost::GetSessionDispatchImagePath() + ".fatstale.img";
    const std::string journal = KioskFileSectorDevice::JournalPathFor(hdd);
    KioskTestRemove(journal.c_str());
    KioskTestRemove((journal + ".bad").c_str());
    ASSERT_TRUE(WriteSyntheticFat16HddImage(hdd));
    FatFaultInjectionGuard guard;
    KioskFileSectorDevice::SetCommitFaultInjection(1);
    EXPECT_FALSE(BootInjector::GetInstance().EnsureOneTimeAutoexecHook(hdd));
    ASSERT_TRUE(TestFileExists(journal));

    // The machine is deleted and a new image created at the same path (same size, new contents)
    std::vector<uint8_t> replacement = TestReadWholeFile(hdd);
    std::fill(replacement.begin(), replacement.end(), static_cast<uint8_t>(0x5A));
    {
        KioskTestOfstream out(hdd.c_str(), std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(replacement.data()), static_cast<std::streamsize>(replacement.size()));
    }
    bool rolled_back = true;
    ASSERT_TRUE(KioskFileSectorDevice::RecoverPendingJournal(hdd, &rolled_back));
    EXPECT_FALSE(rolled_back);
    EXPECT_FALSE(TestFileExists(journal));
    EXPECT_TRUE(TestFileExists(journal + ".bad"));
    EXPECT_EQ(replacement, TestReadWholeFile(hdd)); // Not a single sector overwritten

    // A size change is rejected the same way
    KioskTestRemove((journal + ".bad").c_str());
    ASSERT_TRUE(WriteSyntheticFat16HddImage(hdd));
    KioskFileSectorDevice::SetCommitFaultInjection(1);
    EXPECT_FALSE(BootInjector::GetInstance().EnsureOneTimeAutoexecHook(hdd));
    ASSERT_TRUE(TestFileExists(journal));
    {
        KioskTestOfstream grow(hdd.c_str(), std::ios::binary | std::ios::app);
        const std::vector<uint8_t> pad(4096, 0);
        grow.write(reinterpret_cast<const char*>(pad.data()), static_cast<std::streamsize>(pad.size()));
    }
    ASSERT_TRUE(KioskFileSectorDevice::RecoverPendingJournal(hdd, &rolled_back));
    EXPECT_FALSE(rolled_back);
    EXPECT_TRUE(TestFileExists(journal + ".bad"));

    // Creating a fresh image quarantines any leftover journal up front
    KioskTestRemove((journal + ".bad").c_str());
    {
        KioskTestOfstream j(journal.c_str(), std::ios::binary | std::ios::trunc);
        j << "leftover";
    }
    KioskFileSectorDevice::QuarantinePendingJournal(hdd);
    EXPECT_FALSE(TestFileExists(journal));
    KioskTestRemove((journal + ".bad").c_str());
    KioskTestRemove(hdd.c_str());
}

TEST(KioskFatVolumeTest, FailedCommitRollsBackImmediatelyAndRefusesRetry) {
    const std::string hdd = KioskHost::GetSessionDispatchImagePath() + ".fatretry.img";
    const std::string journal = KioskFileSectorDevice::JournalPathFor(hdd);
    KioskTestRemove(journal.c_str());
    ASSERT_TRUE(WriteSyntheticFat16HddImage(hdd));
    const std::vector<uint8_t> original = TestReadWholeFile(hdd);
    FatFaultInjectionGuard guard;
    {
        KioskFatVolume vol;
        std::string err;
        ASSERT_TRUE(vol.OpenImageFile(hdd, true, &err)) << err;
        ASSERT_TRUE(vol.AddFile(KioskFatVolume::kRootDir, "RETRY.BIN", TestPatternBytes(2000, 3), false, err)) << err;
        KioskFileSectorDevice::SetCommitFaultInjection(1, /*simulate_power_cut=*/false); // I/O error mid-apply
        EXPECT_FALSE(vol.Commit(&err));
        EXPECT_FALSE(vol.IsMounted());
        EXPECT_FALSE(vol.HasPendingChanges());
        EXPECT_FALSE(vol.Commit(&err)); // No second attempt against a half-written image
    }
    EXPECT_FALSE(TestFileExists(journal));
    const std::vector<uint8_t> after = TestReadWholeFile(hdd);
    EXPECT_TRUE(std::equal(original.begin(), original.begin() + kSynthFat16RootOffset + kSynthFat16RootBytes,
                           after.begin()));
    KioskTestRemove(hdd.c_str());
}

TEST(KioskFatVolumeTest, WritersHoldAnExclusivePerImageLock) {
    const std::string hdd = KioskHost::GetSessionDispatchImagePath() + ".fatlock.img";
    ASSERT_TRUE(WriteSyntheticFat16HddImage(hdd));
    // Contention is always probed from a second thread (re-locking on the owner is undefined)
    auto probe_from_other_thread = [&hdd](bool writable) -> bool {
        bool opened = false;
        std::thread t([&]() {
            if (writable) {
                opened = KioskFileSectorDevice::RecoverPendingJournal(hdd, nullptr, /*wait_for_lock=*/false);
            } else {
                FatReadOnlyVfs vfs;
                opened = vfs.OpenImageFile(hdd);
            }
        });
        t.join();
        return opened;
    };
    {
        KioskFatVolume writer;
        std::string err;
        ASSERT_TRUE(writer.OpenImageFile(hdd, true, &err)) << err;
        EXPECT_FALSE(probe_from_other_thread(true));  // Launch-path probe reports busy
        EXPECT_FALSE(probe_from_other_thread(false)); // Readers fail fast instead of stalling the UI
    }
    EXPECT_TRUE(probe_from_other_thread(true));
    {
        FatReadOnlyVfs reader;
        ASSERT_TRUE(reader.OpenImageFile(hdd));
        EXPECT_TRUE(probe_from_other_thread(false));  // Readers share the lock
        EXPECT_FALSE(probe_from_other_thread(true));  // Writers/recovery are excluded
    }
    // A guest-session pin keeps writers out until released
    ASSERT_TRUE(KioskFileSectorDevice::PinForGuestSession(hdd));
    EXPECT_FALSE(probe_from_other_thread(true));
    EXPECT_TRUE(probe_from_other_thread(false));
    KioskFileSectorDevice::ReleaseGuestSessionPin();
    EXPECT_TRUE(probe_from_other_thread(true));
    KioskTestRemove(hdd.c_str());
}

TEST(KioskFatVolumeTest, Fat32WithMirroringDisabledWritesOnlyTheActiveFat) {
    // FAT32 superfloppy with 2 FATs, BPB_ExtFlags = 0x0081 (mirroring off, FAT #1 active)
    const uint32_t total = 32U + 2U * 8U + 600U;
    std::vector<uint8_t> img(static_cast<size_t>(total) * 512U, 0);
    uint8_t* vbr = img.data();
    vbr[0] = 0xEB; vbr[1] = 0x58; vbr[2] = 0x90;
    TestWriteLe16(vbr + 11, 512);
    vbr[13] = 1;
    TestWriteLe16(vbr + 14, 32);
    vbr[16] = 2;
    TestWriteLe32(vbr + 32, total);
    TestWriteLe32(vbr + 36, 8);
    TestWriteLe16(vbr + 40, 0x0081);
    TestWriteLe32(vbr + 44, 2);
    vbr[510] = 0x55; vbr[511] = 0xAA;
    uint8_t* fat0 = img.data() + 32U * 512U;
    uint8_t* fat1 = img.data() + 40U * 512U;
    uint8_t* fats[2] = {fat0, fat1};
    for (int i = 0; i < 2; ++i) {
        TestWriteLe32(fats[i] + 0, 0x0FFFFFF8U);
        TestWriteLe32(fats[i] + 4, 0x0FFFFFFFU);
        TestWriteLe32(fats[i] + 8, 0x0FFFFFFFU);
    }
    const std::vector<uint8_t> fat0_before(fat0, fat0 + 8U * 512U);
    {
        KioskMemorySectorDevice dev(img, KioskMemorySectorDevice::kWritable);
        KioskFatVolume vol;
        std::string err;
        ASSERT_TRUE(vol.Mount(&dev, &err)) << err;
        ASSERT_TRUE(vol.AddFile(KioskFatVolume::kRootDir, "ACTIVE.BIN", TestPatternBytes(3U * 512U, 2), false, err)) << err;
        ASSERT_TRUE(vol.Commit(&err)) << err;
    }
    EXPECT_EQ(fat0_before, std::vector<uint8_t>(fat0, fat0 + 8U * 512U)); // Inactive FAT untouched
    const uint32_t c3 = static_cast<uint32_t>(fat1[12]) | (static_cast<uint32_t>(fat1[13]) << 8);
    EXPECT_EQ(4U, c3); // Active FAT carries the new chain 3 -> 4 -> 5
}

TEST(KioskFatVolumeTest, TrimmedImageMountsWritableButNeverAllocatesPastEof) {
    // The BPB describes a 1.44MB floppy, but the file holds only 100 sectors (data starts at 33)
    std::vector<uint8_t> img;
    ASSERT_TRUE(BootInjector::GetInstance().BuildFat12ImageInMemory({}, img));
    img.resize(100U * 512U);
    KioskMemorySectorDevice dev(img, KioskMemorySectorDevice::kWritable);
    KioskFatVolume vol;
    std::string err;
    ASSERT_TRUE(vol.Mount(&dev, &err)) << err;
    EXPECT_EQ((100U - 33U) * 512U, vol.ComputeFreeBytes());
    EXPECT_FALSE(vol.AddFile(KioskFatVolume::kRootDir, "TOOBIG.BIN", TestPatternBytes(80U * 512U, 1), false, err));
    vol.DiscardChanges();
    EXPECT_TRUE(vol.AddFile(KioskFatVolume::kRootDir, "FITS.BIN", TestPatternBytes(60U * 512U, 1), false, err)) << err;
    EXPECT_TRUE(vol.Commit(&err)) << err;
}

TEST(KioskFatVolumeTest, OddSizedImageStillRollsBack) {
    // Image size not a multiple of 512 (trailing partial sector) must not defeat recovery
    const std::string hdd = KioskHost::GetSessionDispatchImagePath() + ".fatodd.img";
    const std::string journal = KioskFileSectorDevice::JournalPathFor(hdd);
    KioskTestRemove(journal.c_str());
    KioskTestRemove((journal + ".bad").c_str());
    ASSERT_TRUE(WriteSyntheticFat16HddImage(hdd));
    {
        KioskTestOfstream tail(hdd.c_str(), std::ios::binary | std::ios::app);
        tail << "odd-tail";
    }
    const std::vector<uint8_t> original = TestReadWholeFile(hdd);
    FatFaultInjectionGuard guard;
    KioskFileSectorDevice::SetCommitFaultInjection(1);
    EXPECT_FALSE(BootInjector::GetInstance().EnsureOneTimeAutoexecHook(hdd));
    ASSERT_TRUE(TestFileExists(journal));
    bool rolled_back = false;
    ASSERT_TRUE(KioskFileSectorDevice::RecoverPendingJournal(hdd, &rolled_back));
    EXPECT_TRUE(rolled_back);
    EXPECT_FALSE(TestFileExists(journal + ".bad"));
    const std::vector<uint8_t> after = TestReadWholeFile(hdd);
    ASSERT_EQ(original.size(), after.size());
    EXPECT_TRUE(std::equal(original.begin(), original.begin() + kSynthFat16RootOffset + kSynthFat16RootBytes,
                           after.begin()));
    KioskTestRemove(hdd.c_str());
}

TEST(KioskSynthesizerTest, GameLaunchLocksHostReachingZDrivePrograms) {
    // Blocklist covers every Z:\ program that reaches host files, settings, ports or network
    const char* blocked[] = {"MOUNT.COM", "imgmount.com", "IMGMAKE.COM", "VHDMAKE.COM", "BOOT.COM",
                             "CONFIG.COM", "CFGTOOL.COM", "START.COM", "SERIAL.COM", "PARALLEL.COM",
                             "ETHNET.COM", "IPXNET.COM", "LOADROM.COM"};
    for (size_t i = 0; i < sizeof(blocked) / sizeof(blocked[0]); ++i) {
        EXPECT_TRUE(Kiosk_IsHostReachingProgram(blocked[i])) << blocked[i];
    }
    const char* allowed[] = {"MIXER.COM", "MOUSE.COM", "KEYB.COM", "LOADFIX.COM", "KIOSKLCK.COM", "IMGSWAP.COM"};
    for (size_t i = 0; i < sizeof(allowed) / sizeof(allowed[0]); ++i) {
        EXPECT_FALSE(Kiosk_IsHostReachingProgram(allowed[i])) << allowed[i];
    }

    // The lock is engaged after the kiosk's own mounts and immediately before the game
    MachineRecord m;
    m.id = "mach-lock";
    m.archetype_id = KioskArchetypes::DX_386;
    m.boot_mode = BootMode::INTEGRATED_DOS;
    CatalogItemRecord item;
    item.id = "game-lock";
    item.host_container_dir = "C:\\games\\lock";
    item.guest_working_dir = "C:\\GAME";
    item.guest_executable = "GAME.BAT";
    item.return_on_exit = true;
    CaddyBindingRecord cd;
    cd.target_drive = "D";
    cd.slot_order = 1;
    cd.resolved_file_path = "C:\\games\\lock\\cd.iso";
    const std::string conf = ConfigSynthesizer::GetInstance().SynthesizeAutoexec(m, &item, {cd});
    const size_t mount_pos = conf.find("MOUNT C");
    const size_t cd_pos = conf.find("IMGMOUNT D");
    // The emitted command must be the exact registered location (Z:\SYSTEM\, not Z:\)
    EXPECT_EQ("Z:\\SYSTEM\\KIOSKLCK.COM", Kiosk_HostProgramLockCommand());
    EXPECT_STREQ("/SYSTEM/", kKioskLockProgramVfsDir);
    EXPECT_EQ(std::string::npos, conf.find("Z:\\KIOSKLCK.COM"));
    const size_t lock_pos = conf.find("Z:\\SYSTEM\\KIOSKLCK.COM\n");
    const size_t launch_pos = conf.find("C:\\GAME\\GAME.BAT");
    ASSERT_NE(std::string::npos, lock_pos);
    EXPECT_LT(mount_pos, lock_pos);
    EXPECT_LT(cd_pos, lock_pos);
    EXPECT_LT(lock_pos, launch_pos);

    // A machine-only INTEGRATED_DOS boot (deliberate DOS prompt) is not locked
    const std::string prompt_conf = ConfigSynthesizer::GetInstance().SynthesizeAutoexec(m, nullptr, {});
    EXPECT_EQ(std::string::npos, prompt_conf.find("KIOSKLCK"));
}

TEST(KioskBootInjectorTest, KioskGoBatRejectsUnsafeImportedFields) {
    MachineRecord m;
    m.id = "mach-gobat";
    m.os_id = "MSDOS622";
    CatalogItemRecord base;
    base.id = "item-gobat";
    base.guest_working_dir = "C:\\GAMES\\DOOM2";
    base.guest_executable = "DOOM2.EXE";
    base.guest_arguments = "-skill 4";
    base.return_on_exit = true;

    const std::string ok_bat = BootInjector::GetInstance().SynthesizeKioskGoBat(m, base);
    EXPECT_NE(std::string::npos, ok_bat.find("DOOM2.EXE -skill 4\r\n"));

    CatalogItemRecord bad_args = base;
    bad_args.guest_arguments = "-skill 4\r\nDELTREE /Y C:\\";
    CatalogItemRecord bad_dir = base;
    bad_dir.guest_working_dir = "C:\\GAMES\\%COMSPEC%";
    CatalogItemRecord bad_exe = base;
    bad_exe.guest_executable = "DOOM2.EXE > NUL";
    const CatalogItemRecord* bad[] = {&bad_args, &bad_dir, &bad_exe};
    for (size_t i = 0; i < 3; ++i) {
        const std::string bat = BootInjector::GetInstance().SynthesizeKioskGoBat(m, *bad[i]);
        EXPECT_NE(std::string::npos, bat.find("launch command rejected")) << i;
        EXPECT_EQ(std::string::npos, bat.find("DELTREE")) << i;
        EXPECT_EQ(std::string::npos, bat.find("%COMSPEC%")) << i;
        EXPECT_EQ(std::string::npos, bat.find("> NUL")) << i;
        EXPECT_NE(std::string::npos, bat.find("B:\\KIOSKEXT.COM\r\n")) << i; // Still returns to the kiosk
    }
}

TEST(KioskFatVolumeTest, ImageLocksAreKeyedByCanonicalPath) {
    const std::string hdd = KioskHost::GetSessionDispatchImagePath() + ".fatcanon.img";
    ASSERT_TRUE(WriteSyntheticFat16HddImage(hdd));
    const size_t slash = hdd.find_last_of("\\/");
    // A bare file name (no TEMP/TMP: current directory) gets a ".\" alias instead
    const std::string alias = (slash == std::string::npos)
        ? (".\\" + hdd)
        : (hdd.substr(0, slash + 1) + "." + hdd.substr(slash, 1) + hdd.substr(slash + 1));
    ASSERT_NE(hdd, alias);
    {
        KioskFatVolume writer;
        std::string err;
        ASSERT_TRUE(writer.OpenImageFile(hdd, true, &err)) << err;
        bool busy_via_alias = false;
        std::thread t([&]() {
            busy_via_alias = !KioskFileSectorDevice::RecoverPendingJournal(alias, nullptr, /*wait_for_lock=*/false);
        });
        t.join();
        EXPECT_TRUE(busy_via_alias); // "dir/./img" contends with "dir/img"
    }
    KioskTestRemove(hdd.c_str());
}

TEST_F(KioskDatabaseFixture, MutationsBumpChangeGenerationAndUiReloadsWithoutCallbacks) {
    KioskDatabase& db = KioskDatabase::GetInstance();
    KioskUI& ui = KioskUI::GetInstance();
    ui.EnsureCatalogCacheLoaded();
    const size_t machines_before = ui.GetCachedMachines().size();

    const uint64_t gen0 = db.GetChangeGeneration();
    const uint64_t cfg0 = db.GetConfigGeneration();
    MachineRecord m;
    m.id = "mach-generation";
    m.display_name = "Generation Test";
    m.archetype_id = KioskArchetypes::DX_386;
    m.archetype_tier = 3;
    m.boot_mode = BootMode::INTEGRATED_DOS;
    ASSERT_TRUE(db.InsertMachine(m));
    const uint64_t gen1 = db.GetChangeGeneration();
    EXPECT_GT(gen1, gen0);
    EXPECT_EQ(cfg0, db.GetConfigGeneration()); // Not a settings change

    // A failed mutation (duplicate primary key) must not report a change
    EXPECT_FALSE(db.InsertMachine(m));
    EXPECT_EQ(gen1, db.GetChangeGeneration());

    // The UI notices on its own: the data layer no longer calls into KioskUI
    ui.EnsureCatalogCacheLoaded();
    EXPECT_EQ(machines_before + 1, ui.GetCachedMachines().size());

    KioskConfigRecord cfg;
    ASSERT_TRUE(db.GetConfig(cfg));
    cfg.boot_timeout_sec = cfg.boot_timeout_sec + 1;
    ASSERT_TRUE(db.UpdateConfig(cfg));
    EXPECT_GT(db.GetConfigGeneration(), cfg0);
    EXPECT_GT(db.GetChangeGeneration(), gen1);
}

// Phase 9 step 3d-6: the context is a view of the same subsystems GetInstance() returns, so
// converted and unconverted call sites share one database, library service, worker, etc.
TEST(KioskContextTest, ContextRefersToTheCoreSingletons) {
    const KioskContext& ctx = KioskManager::GetInstance().GetContext();
    EXPECT_EQ(&ctx.db, &KioskDatabase::GetInstance());
    EXPECT_EQ(&ctx.library, &KioskLibraryService::GetInstance());
    EXPECT_EQ(&ctx.jobs, &KioskJobWorker::GetInstance());
    EXPECT_EQ(&ctx.boot_injector, &BootInjector::GetInstance());
    EXPECT_EQ(&ctx.usb, &KioskUsbBridge::GetInstance());
    // Stable across calls: callers may hold on to the reference
    EXPECT_EQ(&ctx, &KioskManager::GetInstance().GetContext());
    // The UI uses the context of the manager it was attached to
    KioskUI& ui = KioskUI::GetInstance();
    const bool ui_was_initialized = ui.IsInitialized(); // Leave the UI as this test found it
    EXPECT_TRUE(ui.InitializeContext(KioskManager::GetInstance()));
    EXPECT_EQ(&ctx, &ui.GetCoreContext());
    EXPECT_EQ(&KioskManager::GetInstance(), &ui.GetManager());
    if (!ui_was_initialized) ui.Shutdown();
}

// A manager built on a private core reads its config and default boot target from that core
// only, and tearing it down leaves the process-wide manager, core and guest-session pin alone
TEST(KioskCoreTest, PrivateManagerUsesItsOwnCore) {
    const std::string pinned_image = KioskHost::GetSessionDispatchImagePath() + "_private_mgr_pin.img";
    struct Cleanup {
        std::string path;
        ~Cleanup() {
            KioskFileSectorDevice::ReleaseGuestSessionPin();
            KioskTestRemove(path.c_str());
        }
    } cleanup{pinned_image};
    {
        KioskTestOfstream f(pinned_image.c_str(), std::ios::binary | std::ios::trunc);
        f << "image";
    }
    KioskCore core;
    const KioskContext& ctx = core.Context();
    ASSERT_TRUE(ctx.db.Open(":memory:"));
    KioskDatabase& global_db = KioskManager::GetInstance().GetContext().db;
    const uint64_t global_config_gen = global_db.IsOpen() ? global_db.GetConfigGeneration() : 0;
    const KioskConfigRecord global_cfg = KioskManager::GetInstance().GetConfig();
    // Stands in for the session the process-wide manager is running
    ASSERT_TRUE(KioskFileSectorDevice::PinForGuestSession(pinned_image));
    {
        KioskManager manager(ctx);
        EXPECT_EQ(&manager.GetContext(), &ctx);
        EXPECT_NE(&manager.GetContext(), &KioskManager::GetInstance().GetContext());
        EXPECT_EQ(manager.GetState(), KioskState::DISABLED);

        MachineRecord m;
        m.id = "private-manager-machine";
        m.display_name = "Private Manager Rig";
        m.archetype_id = KioskArchetypes::DX2_486;
        ASSERT_TRUE(ctx.db.InsertMachine(m));
        KioskConfigRecord cfg;
        ASSERT_TRUE(ctx.db.GetConfig(cfg));
        cfg.default_boot_action = "SPECIFIC_MACHINE";
        cfg.default_target_uuid = m.id;
        ASSERT_TRUE(ctx.db.UpdateConfig(cfg));

        ASSERT_TRUE(manager.ReloadConfig());
        EXPECT_EQ(manager.GetConfig().default_target_uuid, m.id);
        EXPECT_EQ(manager.ResolveDefaultBootContext().machine_id, m.id);
        // Launch requests need an initialized manager; this one stays DISABLED
        EXPECT_FALSE(manager.RequestLaunchMachine(m.id));
        EXPECT_EQ(manager.GetState(), KioskState::DISABLED);
    } // ~KioskManager -> Shutdown(): never initialized and holds no pin
    EXPECT_TRUE(ctx.db.IsOpen());                                       // Subsystems untouched
    EXPECT_TRUE(KioskFileSectorDevice::IsPinnedForGuestSession(pinned_image)); // Not its pin
    EXPECT_EQ(global_db.IsOpen() ? global_db.GetConfigGeneration() : 0, global_config_gen);
    EXPECT_EQ(KioskManager::GetInstance().GetConfig().default_target_uuid, global_cfg.default_target_uuid);
}

TEST(KioskCoreTest, GetInstanceReachesTheProcessCore) {
    const KioskContext& core = KioskCore::Get().Context();
    EXPECT_EQ(&core.db, &KioskDatabase::GetInstance());
    EXPECT_EQ(&core.library, &KioskLibraryService::GetInstance());
    EXPECT_EQ(&core.jobs, &KioskJobWorker::GetInstance());
    EXPECT_EQ(&core.boot_injector, &BootInjector::GetInstance());
    EXPECT_EQ(&core.usb, &KioskUsbBridge::GetInstance());
    // KioskManager uses the process-wide core's context itself, not a copy
    EXPECT_EQ(&core, &KioskManager::GetInstance().GetContext());
}

TEST(KioskCoreTest, PrivateCoreHasItsOwnSubsystems) {
    KioskCore core;
    const KioskContext& ctx = core.Context();
    EXPECT_NE(&ctx.db, &KioskDatabase::GetInstance());
    EXPECT_NE(&ctx.library, &KioskLibraryService::GetInstance());
    EXPECT_NE(&ctx.jobs, &KioskJobWorker::GetInstance());
    EXPECT_NE(&ctx.boot_injector, &BootInjector::GetInstance());
    EXPECT_NE(&ctx.usb, &KioskUsbBridge::GetInstance());

    ASSERT_TRUE(ctx.db.Open(":memory:"));
    MachineRecord m;
    m.id = "mach-private-core";
    m.display_name = "Private Core Machine";
    m.archetype_id = KioskArchetypes::DX_386;
    m.archetype_tier = 3;
    ASSERT_TRUE(ctx.db.InsertMachine(m));
    MachineRecord found;
    EXPECT_TRUE(ctx.db.GetMachine(m.id, found));
    // The process-wide catalog never sees it
    KioskDatabase& global = KioskDatabase::GetInstance();
    EXPECT_FALSE(global.IsOpen() && global.GetMachine(m.id, found));
}

// Scratch directory for KioskCoreTest files
static std::string KioskCoreTestTempDir() {
#if defined(_WIN32)
    const char* tmp_env = std::getenv("TEMP");
    return (tmp_env && tmp_env[0] != '\0') ? std::string(tmp_env) : ".";
#else
    return "/tmp";
#endif
}

TEST(KioskCoreTest, PrivateCoreImportCatalogsIntoItsOwnDatabase) {
    // Session-private paths. Declared before the core so the core (and its job) is gone first.
    const std::string base = KioskHost::GetSessionDispatchImagePath() + ".core_import";
    struct Cleanup { // Also on an early ASSERT return
        std::string zip, root;
        ~Cleanup() {
            KioskTestRemove(zip.c_str());
            kiosk_import::RemoveTreeRecursive(root);
        }
    } cleanup{base + ".zip", base + "_root"};

    KioskCore core;
    const KioskContext& ctx = core.Context();
    ASSERT_TRUE(ctx.db.Open(":memory:"));
    KioskJobWorker& global_jobs = KioskJobWorker::GetInstance();
    const uint64_t global_before = global_jobs.GetCompletedJobCount();

    std::vector<uint8_t> fake_exe(128, 0x90);
    fake_exe[0] = 'M'; fake_exe[1] = 'Z';
    std::vector<TestZipFileSpec> specs;
    specs.push_back({"CORE/CORE.EXE", fake_exe, true});
    specs.push_back({"CORE/goggame-1.info", StrToBytes("{\"name\":\"Private Core Game\",\"gameId\":\"1\"}"), false});
    ASSERT_TRUE(WriteSyntheticZipArchive(cleanup.zip, specs));

    IngestOptions opts;
    opts.source_path = cleanup.zip;
    opts.deploy_mode = IngestDeployMode::APPLIANCE_CONTAINER;
    opts.kiosk_data_root = cleanup.root;
    ASSERT_TRUE(ctx.library.StartImport(opts));
    ASSERT_TRUE(ctx.jobs.WaitForIdle(30000));
    EXPECT_EQ(ctx.jobs.GetCompletedJobCount(), 1u);
    EXPECT_EQ(global_jobs.GetCompletedJobCount(), global_before);

    IngestResult res;
    ASSERT_TRUE(ctx.library.TakeImportResult(res));
    ASSERT_TRUE(res.success) << res.error_message;
    CatalogItemRecord item;
    ASSERT_TRUE(ctx.db.GetItem(res.catalog_item_id, item));
    EXPECT_EQ(item.guest_executable, "CORE.EXE");
    MachineRecord container;
    EXPECT_TRUE(ctx.db.GetMachine(item.machine_id, container)); // Container machine made here too
    // The process-wide catalog never sees either
    KioskDatabase& global = KioskDatabase::GetInstance();
    CatalogItemRecord global_item;
    EXPECT_FALSE(global.IsOpen() && global.GetItem(res.catalog_item_id, global_item));
}

TEST(KioskCoreTest, PrivateCoreScanCatalogsIntoItsOwnDatabase) {
    const std::string hdd_path = KioskHost::GetSessionDispatchImagePath() + ".core_scan.img";
    struct Cleanup { // Declared before the core so the scan job is joined first
        std::string file;
        ~Cleanup() { KioskTestRemove(file.c_str()); }
    } cleanup{hdd_path};

    KioskCore core;
    const KioskContext& ctx = core.Context();
    ASSERT_TRUE(ctx.db.Open(":memory:"));
    ASSERT_TRUE(WriteSyntheticFat16HddImage(hdd_path));

    MachineRecord mach;
    mach.id = "mach-private-core-scan";
    mach.display_name = "Private Core Scan Rig";
    mach.archetype_id = KioskArchetypes::DX2_486;
    mach.archetype_tier = 4;
    mach.boot_mode = BootMode::REAL_HDD_BOOT;
    mach.primary_hdd_path = hdd_path;
    ASSERT_TRUE(ctx.db.InsertMachine(mach)); // Only in the private catalog

    ASSERT_TRUE(ctx.library.StartMachineScan(mach.id, mach.display_name));
    ASSERT_TRUE(ctx.jobs.WaitForIdle(30000));
    MachineScanResult res;
    ASSERT_TRUE(ctx.library.TakeScanResult(res));
    ASSERT_TRUE(res.success) << res.summary.error_message;
    EXPECT_EQ(res.summary.newly_inserted, 2);
    EXPECT_EQ(ctx.db.GetItemsForMachine(mach.id).size(), 2u);
    KioskDatabase& global = KioskDatabase::GetInstance();
    EXPECT_TRUE(!global.IsOpen() || global.GetItemsForMachine(mach.id).empty());
}

TEST(KioskCoreTest, PrivateCoreSignaturesComeFromItsOwnDatabase) {
    KioskCore core;
    const KioskContext& ctx = core.Context();
    ASSERT_TRUE(ctx.db.Open(":memory:"));

    ExecutableFingerprint fp;
    fp.header_crc32 = "C0DEC0DE";
    SoftwareSignatureRecord sig;
    sig.exec_filename = "PRIVCORE.EXE";
    sig.file_size_bytes = 1234;
    sig.header_crc32 = fp.header_crc32;
    sig.detected_title = "Private Core Signature";
    sig.item_type = "GAME";
    sig.recommended_archetype = KioskArchetypes::DX_386;
    ASSERT_TRUE(ctx.db.InsertSoftwareSignature(sig));

    SoftwareSignatureRecord matched;
    EXPECT_TRUE(SignatureMatcher::MatchSignature(ctx.db, "C:\\PRIV\\privcore.exe", fp, matched));
    EXPECT_EQ(matched.detected_title, "Private Core Signature");
    EXPECT_FALSE(SignatureMatcher::MatchSignature(KioskDatabase::GetInstance(), "C:\\PRIV\\privcore.exe", fp, matched));
}

// A CUE sheet on one of the bridge's volumes whose BIN lies outside every volume gets no label;
// only the volumes of the bridge passed in count. The bridge's own mount scan, which runs before
// the volume is active, applies the same rule (the volume is listed as scanning meanwhile).
TEST(KioskCoreTest, PrivateCoreCueInspectionUsesItsOwnBridgeVolumes) {
    const std::string base = KioskHost::GetSessionDispatchImagePath();
    const std::string usb_root = base + "_core_cue_usb";
    const std::string cue_path = KioskHost::JoinPath(usb_root, "outside.cue");
    const std::string bin_path = base + "_core_cue_outside.iso";
    struct Cleanup { // Declared before the core, so it runs after the core is gone
        std::string dir, cue, bin;
        ~Cleanup() {
            KioskTestRemove(cue.c_str());
            KioskTestRemove(bin.c_str());
            kiosk_import::RemoveTreeRecursive(dir);
            std::vector<KioskNotice> notices;
            KioskNotices::TakeAll(notices); // The bridge's mount toasts are process-wide
        }
    } cleanup{usb_root, cue_path, bin_path};

    KioskCore core;
    const KioskContext& ctx = core.Context();
    ASSERT_TRUE(ctx.db.Open(":memory:"));
    ASSERT_TRUE(ctx.usb.Initialize("", false));
    ASSERT_TRUE(KioskHost::EnsureDirectoryRecursive(usb_root));
    {
        const std::vector<uint8_t> iso = BuildSyntheticIso9660Bytes("OUTSIDE_CD");
        KioskTestOfstream f(bin_path.c_str(), std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char*>(iso.data()), static_cast<std::streamsize>(iso.size()));
    }
    {
        KioskTestOfstream f(cue_path.c_str(), std::ios::binary | std::ios::trunc);
        f << "FILE \"" << bin_path << "\" BINARY\r\n"
          << "  TRACK 01 MODE1/2048\r\n"
          << "    INDEX 01 00:00:00\r\n";
    }
    ASSERT_TRUE(ctx.usb.OnVolumeMounted(usb_root, "CUE_USB", false));

    // The mount scan inspects the sheet while the volume is still being scanned (not yet active)
    // and applies the same rule: the record it inserted carries no label from outside the volume
    const MediaPoolRecord* at_mount = nullptr;
    const std::vector<MediaPoolRecord> usb_media = ctx.db.GetRemovableUsbMedia();
    for (size_t i = 0; i < usb_media.size(); ++i) {
        if (usb_media[i].media_type == "CDROM_CUE") at_mount = &usb_media[i];
    }
    ASSERT_NE(at_mount, nullptr);
    EXPECT_EQ(at_mount->volume_label, "");

    InspectedMediaInfo on_private;
    ASSERT_TRUE(MediaInspector::InspectMediaFile(ctx.usb, cue_path, on_private));
    EXPECT_EQ(on_private.volume_label, ""); // BIN escapes the private bridge's volume

    // The process-wide bridge has no volume there, so the BIN's label is read as for local media
    InspectedMediaInfo on_global;
    ASSERT_TRUE(MediaInspector::InspectMediaFile(KioskUsbBridge::GetInstance(), cue_path, on_global));
    EXPECT_EQ(on_global.volume_label, "OUTSIDE_CD");

    EXPECT_TRUE(ctx.usb.OnVolumeRemoved(usb_root));
    // Nothing is left marked as scanning: with the volume gone the sheet is local media again
    InspectedMediaInfo after_removal;
    ASSERT_TRUE(MediaInspector::InspectMediaFile(ctx.usb, cue_path, after_removal));
    EXPECT_EQ(after_removal.volume_label, "OUTSIDE_CD");
}

// A relative FILE name can mean two files: DOSBox-X's loader tries it against the working
// directory first, the label reader against the sheet's directory. Both must stay on the volume.
// Here the working-directory reading hits a decoy on the volume while the sheet-relative reading
// (the one whose label would be read) climbs out of it.
TEST(KioskCoreTest, UsbCueContainmentChecksEveryFileTheNameCanMean) {
    const std::string base = KioskHost::GetSessionDispatchImagePath() + "_cue_cwd";
    const std::string usb_root = KioskHost::JoinPath(base, "usb");
    const std::string inner = KioskHost::JoinPath(usb_root, "inner");
    const std::string cue_path = KioskHost::JoinPath(usb_root, "climb.cue");
    char old_cwd[4096] = {0};
#if defined(_WIN32)
    ASSERT_NE(_getcwd(old_cwd, sizeof(old_cwd)), nullptr);
#else
    ASSERT_NE(getcwd(old_cwd, sizeof(old_cwd)), nullptr);
#endif
    struct Cleanup { // Declared before the core, so it runs after the core is gone
        std::string dir, cwd;
        ~Cleanup() {
#if defined(_WIN32)
            (void)_chdir(cwd.c_str());
#else
            (void)chdir(cwd.c_str());
#endif
            kiosk_import::RemoveTreeRecursive(dir);
            std::vector<KioskNotice> notices;
            KioskNotices::TakeAll(notices); // The bridge's mount toasts are process-wide
        }
    } cleanup{base, old_cwd};

    KioskCore core;
    const KioskContext& ctx = core.Context();
    ASSERT_TRUE(ctx.db.Open(":memory:"));
    ASSERT_TRUE(ctx.usb.Initialize("", false));
    ASSERT_TRUE(KioskHost::EnsureDirectoryRecursive(inner));
    ASSERT_TRUE(KioskHost::EnsureDirectoryRecursive(KioskHost::JoinPath(base, "X")));
    ASSERT_TRUE(KioskHost::EnsureDirectoryRecursive(KioskHost::JoinPath(usb_root, "X")));
    const struct { std::string path, label; } isos[] = {
        {KioskHost::JoinPath(KioskHost::JoinPath(base, "X"), "img.bin"), "OUTSIDE_CD"},    // usb/../X
        {KioskHost::JoinPath(KioskHost::JoinPath(usb_root, "X"), "img.bin"), "DECOY_CD"},  // usb/inner/../X
    };
    for (size_t i = 0; i < 2; ++i) {
        const std::vector<uint8_t> iso = BuildSyntheticIso9660Bytes(isos[i].label);
        KioskTestOfstream f(isos[i].path.c_str(), std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char*>(iso.data()), static_cast<std::streamsize>(iso.size()));
    }
    {
        KioskTestOfstream f(cue_path.c_str(), std::ios::binary | std::ios::trunc);
        f << "FILE \"../X/img.bin\" BINARY\r\n"
          << "  TRACK 01 MODE1/2048\r\n"
          << "    INDEX 01 00:00:00\r\n";
    }
    ASSERT_TRUE(ctx.usb.OnVolumeMounted(usb_root, "CWD_USB", false));

#if defined(_WIN32)
    ASSERT_EQ(KioskTestChdir(inner), 0);
#else
    ASSERT_EQ(chdir(inner.c_str()), 0);
#endif
    InspectedMediaInfo info;
    ASSERT_TRUE(MediaInspector::InspectMediaFile(ctx.usb, cue_path, info));
    EXPECT_EQ(info.volume_label, ""); // Not "OUTSIDE_CD"
    // The launch guard applies the same rule
    EXPECT_FALSE(ctx.usb.IsPathContainedInActiveRemovableMount(cue_path));

    EXPECT_TRUE(ctx.usb.OnVolumeRemoved(usb_root));
}

// The mount scan still reads the label when the sheet and its BIN are both on the volume
TEST(KioskCoreTest, UsbMountScanReadsTheLabelOfABinOnTheVolume) {
    const std::string usb_root = KioskHost::GetSessionDispatchImagePath() + "_cue_inside_usb";
    struct Cleanup { // Declared before the core, so it runs after the core is gone
        std::string dir;
        ~Cleanup() {
            kiosk_import::RemoveTreeRecursive(dir);
            std::vector<KioskNotice> notices;
            KioskNotices::TakeAll(notices); // The bridge's mount toasts are process-wide
        }
    } cleanup{usb_root};

    KioskCore core;
    const KioskContext& ctx = core.Context();
    ASSERT_TRUE(ctx.db.Open(":memory:"));
    ASSERT_TRUE(ctx.usb.Initialize("", false));
    ASSERT_TRUE(KioskHost::EnsureDirectoryRecursive(usb_root));
    {
        const std::vector<uint8_t> iso = BuildSyntheticIso9660Bytes("INSIDE_CD");
        KioskTestOfstream f(KioskHost::JoinPath(usb_root, "inside.bin").c_str(), std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char*>(iso.data()), static_cast<std::streamsize>(iso.size()));
    }
    {
        KioskTestOfstream f(KioskHost::JoinPath(usb_root, "inside.cue").c_str(), std::ios::binary | std::ios::trunc);
        f << "FILE \"inside.bin\" BINARY\r\n"
          << "  TRACK 01 MODE1/2048\r\n"
          << "    INDEX 01 00:00:00\r\n";
    }
    ASSERT_TRUE(ctx.usb.OnVolumeMounted(usb_root, "CUE_USB", false));

    const MediaPoolRecord* cue = nullptr;
    const std::vector<MediaPoolRecord> usb_media = ctx.db.GetRemovableUsbMedia();
    for (size_t i = 0; i < usb_media.size(); ++i) {
        if (usb_media[i].media_type == "CDROM_CUE") cue = &usb_media[i];
    }
    ASSERT_NE(cue, nullptr);
    EXPECT_EQ(cue->volume_label, "INSIDE_CD");

    EXPECT_TRUE(ctx.usb.OnVolumeRemoved(usb_root));
}

// DOSBox-X's CUE loader also accepts an unquoted FILE name (GetCueString), so the launch guard
// must check those names too: an unquoted name that climbs out of the volume is refused, and an
// unquoted name of a BIN on the volume still passes.
TEST(KioskCoreTest, UsbCueContainmentChecksUnquotedFileNames) {
    const std::string base = KioskHost::GetSessionDispatchImagePath() + "_cue_unquoted";
    const std::string usb_root = KioskHost::JoinPath(base, "usb");
    struct Cleanup { // Declared before the core, so it runs after the core is gone
        std::string dir;
        ~Cleanup() {
            kiosk_import::RemoveTreeRecursive(dir);
            std::vector<KioskNotice> notices;
            KioskNotices::TakeAll(notices); // The bridge's mount toasts are process-wide
        }
    } cleanup{base};

    KioskCore core;
    const KioskContext& ctx = core.Context();
    ASSERT_TRUE(ctx.db.Open(":memory:"));
    ASSERT_TRUE(ctx.usb.Initialize("", false));
    ASSERT_TRUE(KioskHost::EnsureDirectoryRecursive(usb_root));
    const struct { std::string path, label; } isos[] = {
        {KioskHost::JoinPath(base, "outside.bin"), "OUTSIDE_CD"},
        {KioskHost::JoinPath(usb_root, "inside.bin"), "INSIDE_CD"},
    };
    for (size_t i = 0; i < 2; ++i) {
        const std::vector<uint8_t> iso = BuildSyntheticIso9660Bytes(isos[i].label);
        KioskTestOfstream f(isos[i].path.c_str(), std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char*>(iso.data()), static_cast<std::streamsize>(iso.size()));
    }
    const std::string climb = KioskHost::JoinPath(usb_root, "climb.cue");
    const std::string inside = KioskHost::JoinPath(usb_root, "inside.cue");
    const std::string mixed = KioskHost::JoinPath(usb_root, "mixed.cue");
    const std::string unclosed = KioskHost::JoinPath(usb_root, "unclosed.cue");
    const std::string nul = KioskHost::JoinPath(usb_root, "nul.cue");
    {
        KioskTestOfstream f(climb.c_str(), std::ios::binary | std::ios::trunc);
        f << "FILE ../outside.bin BINARY\r\n  TRACK 01 MODE1/2048\r\n    INDEX 01 00:00:00\r\n";
    }
    {
        KioskTestOfstream f(inside.c_str(), std::ios::binary | std::ios::trunc);
        f << "FILE inside.bin BINARY\r\n  TRACK 01 MODE1/2048\r\n    INDEX 01 00:00:00\r\n";
    }
    {
        // GetCueString: a token that opens a quote but does not close it is re-read up to the
        // next quote, so this names "../outside.bin"
        KioskTestOfstream f(mixed.c_str(), std::ios::binary | std::ios::trunc);
        f << "FILE \"../outside.bin\"x BINARY\r\n  TRACK 01 MODE1/2048\r\n    INDEX 01 00:00:00\r\n";
    }
    {
        // No closing quote: the loader re-reads to the end of the line, and on POSIX keeps the
        // '\r' of a CRLF line, so the name is "../outside.bin\r" there and "../outside.bin" on
        // Windows (text mode); both are checked
        KioskTestOfstream f(unclosed.c_str(), std::ios::binary | std::ios::trunc);
        f << "FILE \"../outside.bin\r\n  TRACK 01 MODE1/2048\r\n    INDEX 01 00:00:00\r\n";
    }
    {
        // A NUL ends what the loader parses of a line but not the line itself, so the FILE line
        // after it is a line of its own
        KioskTestOfstream f(nul.c_str(), std::ios::binary | std::ios::trunc);
        f << "REM";
        f.put('\0');
        f << "\nFILE ../outside.bin BINARY\r\n  TRACK 01 MODE1/2048\r\n    INDEX 01 00:00:00\r\n";
    }
    ASSERT_TRUE(ctx.usb.OnVolumeMounted(usb_root, "UNQ_USB", false));

    std::vector<std::string> raw, resolved;
    ASSERT_TRUE(MediaInspector::ExtractCueReferencedFiles(climb, raw, resolved));
    ASSERT_FALSE(raw.empty());
    EXPECT_EQ(raw[0], "../outside.bin");
    ASSERT_TRUE(MediaInspector::ExtractCueReferencedFiles(mixed, raw, resolved));
    ASSERT_FALSE(raw.empty());
    EXPECT_EQ(raw[0], "../outside.bin");
    ASSERT_TRUE(MediaInspector::ExtractCueReferencedFiles(unclosed, raw, resolved));
    EXPECT_NE(std::find(raw.begin(), raw.end(), std::string("../outside.bin\r")), raw.end());
    EXPECT_NE(std::find(raw.begin(), raw.end(), std::string("../outside.bin")), raw.end());
    ASSERT_TRUE(MediaInspector::ExtractCueReferencedFiles(nul, raw, resolved));
    EXPECT_NE(std::find(raw.begin(), raw.end(), std::string("../outside.bin")), raw.end());

    EXPECT_FALSE(ctx.usb.IsPathContainedInActiveRemovableMount(climb));
    EXPECT_FALSE(ctx.usb.IsPathContainedInActiveRemovableMount(mixed));
    EXPECT_FALSE(ctx.usb.IsPathContainedInActiveRemovableMount(unclosed));
    EXPECT_FALSE(ctx.usb.IsPathContainedInActiveRemovableMount(nul));
    EXPECT_TRUE(ctx.usb.IsPathContainedInActiveRemovableMount(inside));

    EXPECT_TRUE(ctx.usb.OnVolumeRemoved(usb_root));
}

// Creates a relative symbolic link; false where this account cannot (Windows without admin
// rights or Developer Mode)
static bool KioskTestMakeFileLink(const std::string& link, const char* target) {
#if defined(_WIN32)
    // Looked up at run time (the build targets a Windows version that predates it).
    // SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE (2) needs Developer Mode
    typedef BOOLEAN (WINAPI *CreateSymbolicLinkWFn)(LPCWSTR, LPCWSTR, DWORD);
    const CreateSymbolicLinkWFn create_link = reinterpret_cast<CreateSymbolicLinkWFn>(
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "CreateSymbolicLinkW"));
    if (!create_link) return false;
    wchar_t wlink[4096];
    wchar_t wtarget[512];
    if (MultiByteToWideChar(CP_UTF8, 0, link.c_str(), -1, wlink, 4096) == 0 ||
        MultiByteToWideChar(CP_UTF8, 0, target, -1, wtarget, 512) == 0) {
        return false;
    }
    return create_link(wlink, wtarget, 0x2) != 0;
#else
    return symlink(target, link.c_str()) == 0;
#endif
}

// Links must not change which files the CUE check looks at:
// - a FILE entry whose name is a link back to the sheet is a CUE-in-CUE reference, refused
//   instead of recursing until the stack runs out (the mount scan runs this check on insertion);
// - a .cue name that links to a file with another extension is still parsed as a sheet by the
//   loader, so its FILE entries are checked too;
// - a sheet reached through a link has its relative names checked beside the name as given,
//   where the loader looks, as well as beside the target.
TEST(KioskCoreTest, UsbCueContainmentRefusesALinkBackToTheSheet) {
    const std::string usb_root = KioskHost::GetSessionDispatchImagePath() + "_cue_loop_usb";
    const std::string outside = usb_root + "_outside.bin";
    struct Cleanup { // Declared before the core, so it runs after the core is gone
        std::string dir, file;
        ~Cleanup() {
            kiosk_import::RemoveTreeRecursive(dir);
            KioskTestRemove(file.c_str());
            std::vector<KioskNotice> notices;
            KioskNotices::TakeAll(notices); // The bridge's mount toasts are process-wide
        }
    } cleanup{usb_root, outside};

    ASSERT_TRUE(KioskHost::EnsureDirectoryRecursive(usb_root));
    {
        const std::vector<uint8_t> iso = BuildSyntheticIso9660Bytes("OUTSIDE_CD");
        KioskTestOfstream f(outside.c_str(), std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char*>(iso.data()), static_cast<std::streamsize>(iso.size()));
    }
    const std::string cue = KioskHost::JoinPath(usb_root, "loop.cue");
    const std::string game = KioskHost::JoinPath(usb_root, "game.cue");
    {
        KioskTestOfstream f(cue.c_str(), std::ios::binary | std::ios::trunc);
        f << "FILE \"loop.bin\" BINARY\r\n  TRACK 01 MODE1/2048\r\n    INDEX 01 00:00:00\r\n";
    }
    {
        KioskTestOfstream f(KioskHost::JoinPath(usb_root, "sheet.txt").c_str(), std::ios::binary | std::ios::trunc);
        f << "FILE \"" << outside << "\" BINARY\r\n  TRACK 01 MODE1/2048\r\n    INDEX 01 00:00:00\r\n";
    }
    // a/linked.cue -> b/sheet2.txt ("FILE x.bin"): b/x.bin is on the volume, but the loader joins
    // the name to a/, where x.bin is a link out of the volume
    const std::string dir_a = KioskHost::JoinPath(usb_root, "a");
    const std::string dir_b = KioskHost::JoinPath(usb_root, "b");
    ASSERT_TRUE(KioskHost::EnsureDirectoryRecursive(dir_a));
    ASSERT_TRUE(KioskHost::EnsureDirectoryRecursive(dir_b));
    const std::string linked = KioskHost::JoinPath(dir_a, "linked.cue");
    {
        KioskTestOfstream f(KioskHost::JoinPath(dir_b, "sheet2.txt").c_str(), std::ios::binary | std::ios::trunc);
        f << "FILE x.bin BINARY\r\n  TRACK 01 MODE1/2048\r\n    INDEX 01 00:00:00\r\n";
    }
    {
        const std::vector<uint8_t> iso = BuildSyntheticIso9660Bytes("INSIDE_CD");
        KioskTestOfstream f(KioskHost::JoinPath(dir_b, "x.bin").c_str(), std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char*>(iso.data()), static_cast<std::streamsize>(iso.size()));
    }
#if defined(_WIN32)
    const char* sheet2_target = "..\\b\\sheet2.txt";
#else
    const char* sheet2_target = "../b/sheet2.txt";
#endif
    if (!KioskTestMakeFileLink(KioskHost::JoinPath(usb_root, "loop.bin"), "loop.cue") ||
        !KioskTestMakeFileLink(game, "sheet.txt") ||
        !KioskTestMakeFileLink(linked, sheet2_target) ||
        !KioskTestMakeFileLink(KioskHost::JoinPath(dir_a, "x.bin"), outside.c_str())) {
        GTEST_SKIP() << "symbolic links unavailable";
    }

    KioskCore core;
    const KioskContext& ctx = core.Context();
    ASSERT_TRUE(ctx.db.Open(":memory:"));
    ASSERT_TRUE(ctx.usb.Initialize("", false));
    ASSERT_TRUE(ctx.usb.OnVolumeMounted(usb_root, "LOOP_USB", false)); // Returns at all
    EXPECT_FALSE(ctx.usb.IsPathContainedInActiveRemovableMount(cue));
    EXPECT_FALSE(ctx.usb.IsPathContainedInActiveRemovableMount(game));
    EXPECT_FALSE(ctx.usb.IsPathContainedInActiveRemovableMount(linked));
    EXPECT_TRUE(ctx.usb.OnVolumeRemoved(usb_root));
}

TEST(KioskCoreTest, PrivateCoreUsbBridgeRecordsMediaInItsOwnDatabase) {
    KioskCore core;
    const KioskContext& ctx = core.Context();
    ASSERT_TRUE(ctx.db.Open(":memory:"));
    ASSERT_TRUE(ctx.usb.Initialize("", false));
    const size_t global_usb_before = KioskDatabase::GetInstance().IsOpen()
        ? KioskDatabase::GetInstance().GetRemovableUsbMedia().size() : 0;

    const std::string usb_root = KioskHost::JoinPath(KioskCoreTestTempDir(), "dosbox_kiosk_core_usb_sim");
    ASSERT_TRUE(KioskHost::EnsureDirectoryRecursive(usb_root));
    const std::string img = KioskHost::JoinPath(usb_root, "private_core.img");
    struct Cleanup { // Also on an early ASSERT return
        std::string dir, file;
        ~Cleanup() {
            KioskTestRemove(file.c_str());
#if defined(_WIN32)
            KioskTestRmdir(dir);
#else
            rmdir(dir.c_str());
#endif
            std::vector<KioskNotice> notices;
            KioskNotices::TakeAll(notices); // The bridge's mount toasts are process-wide
        }
    } cleanup{usb_root, img};
    {
        std::vector<char> floppy_144(1474560, 0);
        KioskTestOfstream f(img.c_str(), std::ios::binary | std::ios::trunc);
        f.write(floppy_144.data(), static_cast<std::streamsize>(floppy_144.size()));
    }
    ASSERT_TRUE(ctx.usb.OnVolumeMounted(usb_root, "PRIVATE_USB", false));
    EXPECT_EQ(ctx.db.GetRemovableUsbMedia().size(), 1u);
    const size_t global_usb_after = KioskDatabase::GetInstance().IsOpen()
        ? KioskDatabase::GetInstance().GetRemovableUsbMedia().size() : 0;
    EXPECT_EQ(global_usb_after, global_usb_before);

    EXPECT_TRUE(ctx.usb.OnVolumeRemoved(usb_root));
    EXPECT_TRUE(ctx.db.GetRemovableUsbMedia().empty());
}

// The views reach the core through KioskUI::Core(), so a UI initialized with a private core's
// context writes the media pool and new machines into that core's database.
TEST(KioskCoreTest, ViewsUseTheCoreTheUiWasGiven) {
    // Session-private paths. Declared before the core so the files outlive it.
    const std::string img = KioskHost::GetSessionDispatchImagePath() + "_ui_core_floppy.img";
    const std::string hdd = KioskHost::GetSessionDispatchImagePath() + "_ui_core_hdd.img";
    struct FileCleanup {
        std::string a, b;
        ~FileCleanup() { KioskTestRemove(a.c_str()); KioskTestRemove(b.c_str()); }
    } files{img, hdd};
    {
        std::vector<char> floppy_144(1474560, 0);
        KioskTestOfstream f(img.c_str(), std::ios::binary | std::ios::trunc);
        f.write(floppy_144.data(), static_cast<std::streamsize>(floppy_144.size()));
        std::vector<char> mbr(512, 0);
        mbr[510] = static_cast<char>(0x55);
        mbr[511] = static_cast<char>(0xAA);
        KioskTestOfstream h(hdd.c_str(), std::ios::binary | std::ios::trunc);
        h.write(mbr.data(), static_cast<std::streamsize>(mbr.size()));
    }

    KioskCore core;
    const KioskContext& ctx = core.Context();
    ASSERT_TRUE(ctx.db.Open(":memory:"));
    KioskDatabase& global = KioskDatabase::GetInstance();
    const size_t global_media_before = global.IsOpen() ? global.GetAllMedia().size() : 0;
    const size_t global_machines_before = global.IsOpen() ? global.GetAllMachines().size() : 0;

    KioskManager manager(ctx); // Never initialized: it runs no session
    KioskUI& ui = KioskUI::GetInstance();
    // Declared after the core and manager so the UI lets go of them before they are destroyed
    struct UiRestore {
        KioskUI& ui;
        bool was_initialized;
        ~UiRestore() {
            ViewWizard::GetInstance().Reset();
            ui.InitializeContext(KioskManager::GetInstance());
            if (!was_initialized) ui.Shutdown();
        }
    } restore{ui, ui.IsInitialized()};
    ui.EnsureCatalogCacheLoaded(); // Whatever the previous core had
    // A wizard draft holding an id from the previous core's media pool
    ViewWizard& wiz = ViewWizard::GetInstance();
    wiz.Reset();
    wiz.SetInstallerFloppyMediaId("media-from-the-previous-core");
    ASSERT_TRUE(ui.InitializeContext(manager));
    EXPECT_EQ(&KioskUI::Manager(), &manager);
    EXPECT_EQ(&KioskUI::Core(), &ctx);
    EXPECT_EQ(&KioskUI::Core().library, &ctx.library);
    EXPECT_EQ(&KioskUI::Core().usb, &ctx.usb);
    // The catalog cache reloads from the new core's (empty) database
    ui.EnsureCatalogCacheLoaded();
    EXPECT_TRUE(ui.GetCachedMedia().empty());
    EXPECT_TRUE(ui.GetCachedMachines().empty());

    // Carousel: the media pool
    std::vector<std::string> batch(1, img);
    int already = 0, failed = 0;
    EXPECT_EQ(ViewCarousel::AddMultipleMediaFilesToPool(batch, already, failed), 1);
    EXPECT_EQ(ctx.db.GetAllMedia().size(), 1u);
    ui.EnsureCatalogCacheLoaded();
    EXPECT_EQ(ui.GetCachedMedia().size(), 1u);

    // Wizard: a new machine on an existing HDD image. The switch dropped the old draft's
    // installer id, which the private media pool does not have (the commit would fail otherwise).
    ASSERT_TRUE(wiz.SelectArchetype(KioskArchetypes::DX2_486));
    wiz.SetDisplayName("Private Core Rig");
    wiz.SetBootMode(BootMode::REAL_HDD_BOOT);
    wiz.SetHddSizeMb(250);
    wiz.SetPrimaryHddPath(hdd);
    wiz.SetCreateBlankHddOnDisk(false);
    std::string machine_id, err;
    ASSERT_TRUE(wiz.CommitMachine(machine_id, err)) << err;
    MachineRecord found;
    EXPECT_TRUE(ctx.db.GetMachine(machine_id, found));

    // Settings and "Set as Default Boot" write to the UI's manager, whose default boot target
    // follows; the process-wide manager never sees the change
    const KioskConfigRecord global_cfg_before = KioskManager::GetInstance().GetConfig();
    KioskConfigRecord cfg;
    ASSERT_TRUE(ctx.db.GetConfig(cfg));
    const uint64_t private_config_gen = ctx.db.GetConfigGeneration();
    cfg.default_boot_action = "SPECIFIC_MACHINE";
    cfg.default_target_uuid = machine_id;
    EXPECT_TRUE(ui.SaveConfig(cfg));
    EXPECT_GT(ctx.db.GetConfigGeneration(), private_config_gen);
    EXPECT_EQ(manager.GetConfig().default_target_uuid, machine_id);
    EXPECT_EQ(manager.ResolveDefaultBootContext().machine_id, machine_id);
    ui.EnsureCatalogCacheLoaded();
    EXPECT_EQ(ui.GetCachedConfig().default_target_uuid, machine_id); // Read from the manager's core
    // The watchdog previews what the UI's manager will boot (it used to read the process-wide one)
    ViewWatchdog::GetInstance().RefreshPreview();
    EXPECT_EQ(ViewWatchdog::GetInstance().GetCachedPreview().title, "Private Core Rig");
    EXPECT_EQ(KioskManager::GetInstance().GetConfig().default_target_uuid, global_cfg_before.default_target_uuid);
    EXPECT_EQ(KioskManager::GetInstance().GetConfig().default_boot_action, global_cfg_before.default_boot_action);

    // The process-wide catalog never sees either
    EXPECT_EQ(global.IsOpen() ? global.GetAllMedia().size() : 0, global_media_before);
    EXPECT_EQ(global.IsOpen() ? global.GetAllMachines().size() : 0, global_machines_before);
    EXPECT_FALSE(global.IsOpen() && global.GetMachine(machine_id, found));
}

// A smoke test of ~KioskCore()'s ordering: that the library is still alive when the job reads
// it is only provable under a sanitizer (ASan/TSan) or with a destruction probe.
TEST(KioskCoreTest, TeardownLetsTheRunningJobFinishAndDropsTheQueue) {
    std::atomic<bool> started(false), finished(false), queued_ran(false);
    std::atomic<bool> saw_library(false);
    {
        KioskCore core;
        const KioskContext& ctx = core.Context();
        ASSERT_TRUE(ctx.jobs.Submit("slow", [&]() {
            started = true;
            // Run until teardown has begun (and dropped the queued job), whatever the timing
            while (!ctx.jobs.IsStopping()) std::this_thread::yield();
            // Still alive: ~KioskCore() joins the worker before destroying any member
            saw_library = !ctx.library.IsImportInFlight();
            finished = true;
        }));
        while (!started) std::this_thread::yield();
        ASSERT_TRUE(ctx.jobs.Submit("queued", [&]() { queued_ran = true; }));
    }
    EXPECT_TRUE(finished);
    EXPECT_TRUE(saw_library);
    EXPECT_FALSE(queued_ran);
}

TEST(KioskLifecycleTableTest, OnlyListedTransitionsAreLegal) {
    typedef KioskState S;
    // Happy path
    EXPECT_TRUE(KioskManager::IsLegalTransition(S::STATE_KIOSK_BOOT, S::STATE_COUNTDOWN_IDLE));
    EXPECT_TRUE(KioskManager::IsLegalTransition(S::STATE_COUNTDOWN_IDLE, S::STATE_SHELL_INTERACTIVE));
    EXPECT_TRUE(KioskManager::IsLegalTransition(S::STATE_SHELL_INTERACTIVE, S::STATE_SYNTHESIZE_LAUNCH));
    EXPECT_TRUE(KioskManager::IsLegalTransition(S::STATE_SYNTHESIZE_LAUNCH, S::STATE_EMULATION_RUNNING));
    EXPECT_TRUE(KioskManager::IsLegalTransition(S::STATE_EMULATION_RUNNING, S::STATE_RUNTIME_OVERLAY));
    EXPECT_TRUE(KioskManager::IsLegalTransition(S::STATE_RUNTIME_OVERLAY, S::STATE_EMULATION_RUNNING));
    EXPECT_TRUE(KioskManager::IsLegalTransition(S::STATE_RUNTIME_OVERLAY, S::STATE_SHELL_INTERACTIVE));
    EXPECT_TRUE(KioskManager::IsLegalTransition(S::STATE_EMULATION_RUNNING, S::DISABLED));
    // Rejected: launching mid-session, skipping synthesis, leaving DISABLED, self-loops
    EXPECT_FALSE(KioskManager::IsLegalTransition(S::STATE_EMULATION_RUNNING, S::STATE_SYNTHESIZE_LAUNCH));
    EXPECT_FALSE(KioskManager::IsLegalTransition(S::STATE_RUNTIME_OVERLAY, S::STATE_SYNTHESIZE_LAUNCH));
    EXPECT_FALSE(KioskManager::IsLegalTransition(S::STATE_SYNTHESIZE_LAUNCH, S::STATE_SYNTHESIZE_LAUNCH));
    EXPECT_FALSE(KioskManager::IsLegalTransition(S::STATE_SHELL_INTERACTIVE, S::STATE_EMULATION_RUNNING));
    EXPECT_FALSE(KioskManager::IsLegalTransition(S::STATE_SHELL_INTERACTIVE, S::STATE_SHELL_INTERACTIVE));
    EXPECT_FALSE(KioskManager::IsLegalTransition(S::DISABLED, S::STATE_SHELL_INTERACTIVE));
}

TEST_F(KioskDatabaseFixture, LifecycleRejectsOutOfOrderRequests) {
    KioskManager& km = KioskManager::GetInstance();
    ASSERT_TRUE(km.Initialize("", ""));
    km.CancelWatchdog();
    ASSERT_EQ(KioskState::STATE_SHELL_INTERACTIVE, km.GetState());

    // Synthesis without a request does nothing
    std::string conf;
    EXPECT_FALSE(km.SynthesizeAndPrepareLaunch(conf));
    EXPECT_EQ(KioskState::STATE_SHELL_INTERACTIVE, km.GetState());

    ASSERT_TRUE(km.RequestDefaultDosboxLaunch());
    // A second launch request while one is pending is refused
    EXPECT_FALSE(km.RequestDefaultDosboxLaunch());
    ASSERT_TRUE(km.SynthesizeAndPrepareLaunch(conf));
    ASSERT_EQ(KioskState::STATE_EMULATION_RUNNING, km.GetState());
    // ... and so is a launch while a session is running
    EXPECT_FALSE(km.RequestDefaultDosboxLaunch());
    EXPECT_EQ(KioskState::STATE_EMULATION_RUNNING, km.GetState());

    // Ending the session twice (overlay abort, then the unwinding handler) counts once
    const int sessions = km.GetCompletedSessionCount();
    km.EnterRuntimeOverlay();
    km.AbortSessionToShell();
    km.OnGuestShutdown(KioskShutdownReason::USER_OVERLAY_ABORT);
    km.OnGuestShutdown(KioskShutdownReason::SHELL_EXIT);
    EXPECT_EQ(sessions + 1, km.GetCompletedSessionCount());
    EXPECT_EQ(KioskShutdownReason::USER_OVERLAY_ABORT, km.GetLastShutdownReason());
    EXPECT_EQ(KioskState::STATE_SHELL_INTERACTIVE, km.GetState());

    // Resume / overlay calls outside a session are ignored
    km.ResumeEmulation();
    km.EnterRuntimeOverlay();
    EXPECT_EQ(KioskState::STATE_SHELL_INTERACTIVE, km.GetState());
    km.Shutdown();
}

TEST(KioskFatVolumeTest, PowerTornSectorIsStillRolledBack) {
    // A power cut can leave a journaled sector holding neither the original nor the new bytes.
    const std::string hdd = KioskHost::GetSessionDispatchImagePath() + ".fattorn.img";
    const std::string journal = KioskFileSectorDevice::JournalPathFor(hdd);
    KioskTestRemove(journal.c_str());
    KioskTestRemove((journal + ".bad").c_str());
    ASSERT_TRUE(WriteSyntheticFat16HddImage(hdd));
    const std::vector<uint8_t> original = TestReadWholeFile(hdd);
    FatFaultInjectionGuard guard;
    KioskFileSectorDevice::SetCommitFaultInjection(1);
    EXPECT_FALSE(BootInjector::GetInstance().EnsureOneTimeAutoexecHook(hdd));
    ASSERT_TRUE(TestFileExists(journal));
    {
        // The first journaled sector (FAT 0, sector 0) was fully applied before the cut.
        // Tear it inside the changed bytes: keep the first changed byte new and put every
        // later changed byte back to the original, so the sector is genuinely mixed.
        const std::vector<uint8_t> applied = TestReadWholeFile(hdd);
        std::vector<size_t> changed;
        for (size_t b = 0; b < 512U; ++b) {
            if (applied[kSynthFat16FatOffset + b] != original[kSynthFat16FatOffset + b]) changed.push_back(b);
        }
        ASSERT_GE(changed.size(), 2U); // A FAT16 EOC entry changes two bytes (0x0000 -> 0xFFFF)
        KioskTestFstream f(hdd, std::ios::in | std::ios::out | std::ios::binary);
        for (size_t k = 1; k < changed.size(); ++k) {
            f.seekp(static_cast<std::streamoff>(kSynthFat16FatOffset + changed[k]));
            f.put(static_cast<char>(original[kSynthFat16FatOffset + changed[k]]));
        }
        f.close();
        const std::vector<uint8_t> torn = TestReadWholeFile(hdd);
        const std::vector<uint8_t> torn_sector(torn.begin() + kSynthFat16FatOffset, torn.begin() + kSynthFat16FatOffset + 512U);
        EXPECT_NE(std::vector<uint8_t>(original.begin() + kSynthFat16FatOffset, original.begin() + kSynthFat16FatOffset + 512U),
                  torn_sector);
        EXPECT_NE(std::vector<uint8_t>(applied.begin() + kSynthFat16FatOffset, applied.begin() + kSynthFat16FatOffset + 512U),
                  torn_sector);
    }
    bool rolled_back = false;
    ASSERT_TRUE(KioskFileSectorDevice::RecoverPendingJournal(hdd, &rolled_back));
    EXPECT_TRUE(rolled_back);
    EXPECT_FALSE(TestFileExists(journal + ".bad"));
    const std::vector<uint8_t> after = TestReadWholeFile(hdd);
    EXPECT_TRUE(std::equal(original.begin(), original.begin() + kSynthFat16RootOffset + kSynthFat16RootBytes,
                           after.begin()));
    KioskTestRemove(hdd.c_str());
}

TEST(KioskFatVolumeTest, CommitIsOnlyAcknowledgedAfterDurableCommitPoint) {
    const std::string hdd = KioskHost::GetSessionDispatchImagePath() + ".fatcp.img";
    const std::string journal = KioskFileSectorDevice::JournalPathFor(hdd);
    KioskTestRemove(journal.c_str());
    ASSERT_TRUE(WriteSyntheticFat16HddImage(hdd));
    const std::vector<uint8_t> original = TestReadWholeFile(hdd);
    FatFaultInjectionGuard guard;
    KioskFileSectorDevice::SetCommitInvalidateFault(true);
    // Every sector was applied, but the journal could not be invalidated: report failure and
    // roll back so a later recovery can never revert an acknowledged write.
    EXPECT_FALSE(BootInjector::GetInstance().EnsureOneTimeAutoexecHook(hdd));
    KioskFileSectorDevice::SetCommitInvalidateFault(false);
    EXPECT_FALSE(TestFileExists(journal));
    const std::vector<uint8_t> after = TestReadWholeFile(hdd);
    EXPECT_TRUE(std::equal(original.begin(), original.begin() + kSynthFat16RootOffset + kSynthFat16RootBytes,
                           after.begin()));
    EXPECT_TRUE(BootInjector::GetInstance().EnsureOneTimeAutoexecHook(hdd)); // Clean retry works
    KioskTestRemove(hdd.c_str());
}

TEST(KioskFatVolumeTest, GuestPinIsRefusedWhileAJournalIsPending) {
    const std::string hdd = KioskHost::GetSessionDispatchImagePath() + ".fatpin.img";
    const std::string journal = KioskFileSectorDevice::JournalPathFor(hdd);
    KioskTestRemove(journal.c_str());
    ASSERT_TRUE(WriteSyntheticFat16HddImage(hdd));
    FatFaultInjectionGuard guard;
    KioskFileSectorDevice::SetCommitFaultInjection(0);
    EXPECT_FALSE(BootInjector::GetInstance().EnsureOneTimeAutoexecHook(hdd));
    ASSERT_TRUE(KioskFileSectorDevice::HasPendingJournal(hdd));
    EXPECT_FALSE(KioskFileSectorDevice::PinForGuestSession(hdd)); // Never mount a half-written image
    ASSERT_TRUE(KioskFileSectorDevice::RecoverPendingJournal(hdd));
    EXPECT_TRUE(KioskFileSectorDevice::PinForGuestSession(hdd));
    KioskFileSectorDevice::ReleaseGuestSessionPin();
    KioskTestRemove(hdd.c_str());
}

TEST(KioskFatVolumeTest, AliasPathsShareOneJournalIdentity) {
    const std::string hdd = KioskHost::GetSessionDispatchImagePath() + ".fatalias.img";
    const size_t slash = hdd.find_last_of("\\/");
    // A bare file name (no TEMP/TMP: current directory) gets a ".\" alias instead
    const std::string alias = (slash == std::string::npos)
        ? (".\\" + hdd)
        : (hdd.substr(0, slash + 1) + "." + hdd.substr(slash, 1) + hdd.substr(slash + 1));
    ASSERT_NE(hdd, alias);
    ASSERT_TRUE(WriteSyntheticFat16HddImage(hdd));
    EXPECT_EQ(KioskFileSectorDevice::JournalPathFor(hdd), KioskFileSectorDevice::JournalPathFor(alias));
    KioskTestRemove(KioskFileSectorDevice::JournalPathFor(hdd).c_str());
    FatFaultInjectionGuard guard;
    KioskFileSectorDevice::SetCommitFaultInjection(1);
    EXPECT_FALSE(BootInjector::GetInstance().EnsureOneTimeAutoexecHook(alias)); // Interrupted via the alias
    EXPECT_TRUE(KioskFileSectorDevice::HasPendingJournal(hdd));               // ... visible via the real path
    FatReadOnlyVfs vfs;
    EXPECT_FALSE(vfs.OpenImageFile(hdd)); // A reader via the other spelling still refuses the torn image
    ASSERT_TRUE(KioskFileSectorDevice::RecoverPendingJournal(hdd));
    EXPECT_FALSE(KioskFileSectorDevice::HasPendingJournal(alias));
    KioskTestRemove(hdd.c_str());
}

TEST(KioskFatVolumeTest, ReplacementImageWithSameSizeAndAnchorIsNotRolledBack) {
    const std::string hdd = KioskHost::GetSessionDispatchImagePath() + ".fatrepl.img";
    const std::string journal = KioskFileSectorDevice::JournalPathFor(hdd);
    KioskTestRemove(journal.c_str());
    KioskTestRemove((journal + ".bad").c_str());
    ASSERT_TRUE(WriteSyntheticFat16HddImage(hdd));
    FatFaultInjectionGuard guard;
    KioskFileSectorDevice::SetCommitFaultInjection(1);
    EXPECT_FALSE(BootInjector::GetInstance().EnsureOneTimeAutoexecHook(hdd));
    ASSERT_TRUE(TestFileExists(journal));

    // Same size, same MBR/anchor sector, but a different FAT and root directory
    std::vector<uint8_t> replacement = TestReadWholeFile(hdd);
    std::fill(replacement.begin() + kSynthFat16FatOffset,
              replacement.begin() + kSynthFat16RootOffset + kSynthFat16RootBytes, static_cast<uint8_t>(0x5A));
    {
        KioskTestOfstream out(hdd.c_str(), std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(replacement.data()), static_cast<std::streamsize>(replacement.size()));
    }
    bool rolled_back = true;
    ASSERT_TRUE(KioskFileSectorDevice::RecoverPendingJournal(hdd, &rolled_back));
    EXPECT_FALSE(rolled_back);
    EXPECT_TRUE(TestFileExists(journal + ".bad"));
    EXPECT_EQ(replacement, TestReadWholeFile(hdd)); // Not a single byte written
    KioskTestRemove((journal + ".bad").c_str());
    KioskTestRemove(hdd.c_str());
}

namespace {
bool TestMakeDir(const std::string& p) {
#if defined(_WIN32)
    return KioskTestMkdir(p) == 0;
#else
    return mkdir(p.c_str(), 0700) == 0;
#endif
}
bool TestRemoveDir(const std::string& p) {
#if defined(_WIN32)
    return KioskTestRmdir(p) == 0;
#else
    return rmdir(p.c_str()) == 0;
#endif
}
} // anonymous namespace

TEST(KioskFatVolumeTest, InaccessibleJournalOrImageKeepsTheJournal) {
    const std::string hdd = KioskHost::GetSessionDispatchImagePath() + ".fatinacc.img";
    const std::string journal = KioskFileSectorDevice::JournalPathFor(hdd);
    KioskTestRemove(journal.c_str());

    // 1. A journal path that exists but cannot be opened as a file is an I/O error, not "absent"
    ASSERT_TRUE(WriteSyntheticFat16HddImage(hdd));
    ASSERT_TRUE(TestMakeDir(journal));
    EXPECT_TRUE(KioskFileSectorDevice::HasPendingJournal(hdd));
    EXPECT_FALSE(KioskFileSectorDevice::RecoverPendingJournal(hdd)); // Fails, keeps it
    FatReadOnlyVfs vfs;
    EXPECT_FALSE(vfs.OpenImageFile(hdd));                            // Readers still refuse
    EXPECT_FALSE(KioskFileSectorDevice::PinForGuestSession(hdd));    // Guests still refuse
    ASSERT_TRUE(TestRemoveDir(journal));

    // 2. An image that exists but cannot be opened must not get its journal quarantined
    FatFaultInjectionGuard guard;
    KioskFileSectorDevice::SetCommitFaultInjection(1);
    EXPECT_FALSE(BootInjector::GetInstance().EnsureOneTimeAutoexecHook(hdd));
    ASSERT_TRUE(TestFileExists(journal));
    const std::string parked = hdd + ".parked";
    KioskTestRemove(parked.c_str());
    ASSERT_TRUE(KioskHost::RenameFile(hdd, parked));
    ASSERT_TRUE(TestMakeDir(hdd)); // Present, but not openable as an image
    EXPECT_FALSE(KioskFileSectorDevice::RecoverPendingJournal(hdd));
    EXPECT_TRUE(TestFileExists(journal));
    EXPECT_FALSE(TestFileExists(journal + ".bad"));
    ASSERT_TRUE(TestRemoveDir(hdd));
    ASSERT_TRUE(KioskHost::RenameFile(parked, hdd));
    bool rolled_back = false;
    EXPECT_TRUE(KioskFileSectorDevice::RecoverPendingJournal(hdd, &rolled_back));
    EXPECT_TRUE(rolled_back);
    KioskTestRemove(hdd.c_str());
}

TEST(KioskFatVolumeTest, PowerCutDuringRollbackAfterFailedCommitPointRecovers) {
    // The zeroed header may already be on disk when its fsync fails. The commit must restore a
    // valid journal before undoing anything, so a power cut mid-rollback is still recoverable.
    const std::string hdd = KioskHost::GetSessionDispatchImagePath() + ".fatrbcut.img";
    const std::string journal = KioskFileSectorDevice::JournalPathFor(hdd);
    KioskTestRemove(journal.c_str());
    KioskTestRemove((journal + ".bad").c_str());
    ASSERT_TRUE(WriteSyntheticFat16HddImage(hdd));
    const std::vector<uint8_t> original = TestReadWholeFile(hdd);
    FatFaultInjectionGuard guard;
    KioskFileSectorDevice::SetCommitInvalidateFault(true);
    KioskFileSectorDevice::SetRollbackFaultInjection(1);
    EXPECT_FALSE(BootInjector::GetInstance().EnsureOneTimeAutoexecHook(hdd));
    ASSERT_TRUE(TestFileExists(journal)); // Restored to a valid undo record, not inert
    EXPECT_NE(original, TestReadWholeFile(hdd)); // Half rolled back
    bool rolled_back = false;
    ASSERT_TRUE(KioskFileSectorDevice::RecoverPendingJournal(hdd, &rolled_back));
    EXPECT_TRUE(rolled_back);
    EXPECT_FALSE(TestFileExists(journal + ".bad"));
    const std::vector<uint8_t> after = TestReadWholeFile(hdd);
    EXPECT_TRUE(std::equal(original.begin(), original.begin() + kSynthFat16RootOffset + kSynthFat16RootBytes,
                           after.begin()));
    KioskTestRemove(hdd.c_str());
}

TEST(KioskFatVolumeTest, HostAutoexecRetryAfterFailedDirectorySyncSyncsAgain) {
    const std::string path = KioskHost::GetSessionDispatchImagePath() + ".host_retry.bat";
    {
        KioskTestOfstream out(path.c_str(), std::ios::binary | std::ios::trunc);
        out << "@ECHO OFF\r\n";
    }
    // First attempt: the hooked file is renamed into place but the directory sync fails
    KioskSetDirectorySyncFaultInjection(true);
    EXPECT_FALSE(BootInjector::GetInstance().EnsureOneTimeAutoexecHook(path));
    const std::vector<uint8_t> bytes = TestReadWholeFile(path);
    ASSERT_NE(std::string::npos, std::string(bytes.begin(), bytes.end()).find("KIOSKGO.BAT"));
    // A retry that finds the hook must still sync the directory before reporting success
    KioskSetDirectorySyncFaultInjection(true);
    EXPECT_FALSE(BootInjector::GetInstance().EnsureOneTimeAutoexecHook(path));
    EXPECT_TRUE(BootInjector::GetInstance().EnsureOneTimeAutoexecHook(path));
    KioskSetDirectorySyncFaultInjection(false);
    KioskTestRemove(path.c_str());
}

// ----------------------------------------------------------------------------
// Phase 9 step 3d: the core reaches the UI only through KioskFrontend / KioskNotices
// ----------------------------------------------------------------------------

namespace {

class RecordingFrontend : public KioskFrontend {
public:
    int headless_inits = 0;
    int shutdowns = 0;
    int catalog_changes = 0;
    int overlay_entries = 0;
    int device_events = 0;
    const KioskContext* headless_ctx = nullptr;
    KioskManager* headless_manager = nullptr;

    bool InitializeHeadless(KioskManager& manager) override {
        ++headless_inits;
        headless_manager = &manager;
        headless_ctx = &manager.GetContext();
        return true;
    }
    void Shutdown() override { ++shutdowns; }
    bool HasDisplay() const override { return false; }
    std::string GetToolkitVersion() const override { return "recording"; }
    void OnCatalogChanged() override { ++catalog_changes; }
    void OnPreBootLoopBegin() override {}
    void OnPreBootLoopEnd() override {}
    void OnInputDeviceEvent(const SDL_Event&) override { ++device_events; }
    void OnEnterRuntimeOverlay() override { ++overlay_entries; }
};

struct ScopedFrontend {
    KioskFrontend* previous;
    explicit ScopedFrontend(KioskFrontend* f) : previous(KioskManager::GetInstance().GetFrontend()) {
        KioskManager::GetInstance().SetFrontend(f);
    }
    ~ScopedFrontend() {
        KioskManager::GetInstance().Shutdown(); // No-op when the test already shut down
        KioskManager::GetInstance().SetFrontend(previous);
    }
};

} // anonymous namespace

TEST(KioskFrontendTest, ManagerDrivesTheUiThroughTheInstalledFrontend) {
    RecordingFrontend fake;
    ScopedFrontend scoped(&fake);
    KioskManager& mgr = KioskManager::GetInstance();
    mgr.SetKioskModeActive(true);
    ASSERT_TRUE(mgr.Initialize(":memory:", ""));
    EXPECT_EQ(1, fake.headless_inits);
    EXPECT_EQ(&mgr.GetContext(), fake.headless_ctx); // The UI gets the manager's subsystems
    EXPECT_EQ(&mgr, fake.headless_manager);          // ... and serves that manager
    EXPECT_EQ(1, fake.catalog_changes);

    SDL_Event hotplug;
    std::memset(&hotplug, 0, sizeof(hotplug));
    hotplug.type = SDL_CONTROLLERDEVICEADDED;
    EXPECT_FALSE(mgr.HandlePreBootInputEvent(hotplug));
    EXPECT_EQ(1, fake.device_events);

    ASSERT_TRUE(mgr.RequestDefaultDosboxLaunch());
    std::string conf;
    ASSERT_TRUE(mgr.SynthesizeAndPrepareLaunch(conf));
    mgr.EnterRuntimeOverlay();
    EXPECT_EQ(1, fake.overlay_entries);
    mgr.AbortSessionToShell(); // Session return: cached catalog views (play counts) are stale
    EXPECT_EQ(2, fake.catalog_changes);

    mgr.Shutdown();
    EXPECT_EQ(1, fake.shutdowns);
    mgr.Shutdown(); // Already shut down: the frontend is not called again
    EXPECT_EQ(1, fake.shutdowns);
}

TEST(KioskFrontendTest, HeadlessManagerRunsWithoutAFrontend) {
    ScopedFrontend scoped(nullptr);
    KioskManager& mgr = KioskManager::GetInstance();
    mgr.SetKioskModeActive(true);
    ASSERT_TRUE(mgr.Initialize(":memory:", ""));
    ASSERT_TRUE(mgr.RequestDefaultDosboxLaunch());
    std::string conf;
    ASSERT_TRUE(mgr.SynthesizeAndPrepareLaunch(conf));
    mgr.EnterRuntimeOverlay();
    EXPECT_EQ(KioskState::STATE_RUNTIME_OVERLAY, mgr.GetState());
    mgr.AbortSessionToShell();
    EXPECT_EQ(KioskState::STATE_SHELL_INTERACTIVE, mgr.GetState());
    mgr.Shutdown();
}

TEST(KioskUsbBridgeTest, ScansReuseOnePersistentWorkerThread) {
    KioskUsbBridge& bridge = KioskUsbBridge::GetInstance();
    ASSERT_TRUE(bridge.Initialize("", false)); // No host drive scans; rescans still run on the worker
    const uint64_t starts = bridge.GetScanWorkerStartCount();

    for (int i = 0; i < 5; ++i) {
        bridge.RescanNow();
        ASSERT_TRUE(bridge.WaitForScanIdle(5000));
    }
    // A burst coalesces: while the first pass is held open, four more requests collapse into
    // exactly one follow-up pass. The hook state is shared-owned and released on every exit.
    struct PassGate {
        std::atomic<bool> entered{false};
        std::atomic<bool> release{false};
    };
    std::shared_ptr<PassGate> gate = std::make_shared<PassGate>();
    bridge.SetScanPassHookForTest([gate]() {
        gate->entered.store(true);
        while (!gate->release.load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    });
    struct HookCleanup {
        std::shared_ptr<PassGate> gate;
        ~HookCleanup() {
            gate->release.store(true);
            KioskUsbBridge::GetInstance().WaitForScanIdle(5000);
            KioskUsbBridge::GetInstance().SetScanPassHookForTest(std::function<void()>());
        }
    } hook_cleanup{gate};
    const uint64_t passes_before_burst = bridge.GetScanPassCount();
    bridge.RescanNow();
    for (int i = 0; i < 5000 && !gate->entered.load(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    ASSERT_TRUE(gate->entered.load()); // The first pass is now running and held
    for (int i = 0; i < 4; ++i) {
        bridge.RescanNow();
    }
    gate->release.store(true);
    ASSERT_TRUE(bridge.WaitForScanIdle(5000));
    EXPECT_EQ(passes_before_burst + 2, bridge.GetScanPassCount());
    EXPECT_EQ(starts + 1, bridge.GetScanWorkerStartCount());

    // Shutdown joins the worker; the next scan after re-initialization starts a fresh one
    bridge.Shutdown();
    ASSERT_TRUE(bridge.Initialize("", false));
    bridge.RescanNow();
    ASSERT_TRUE(bridge.WaitForScanIdle(5000));
    EXPECT_EQ(starts + 2, bridge.GetScanWorkerStartCount());
    bridge.Shutdown();
    EXPECT_TRUE(bridge.WaitForScanIdle(0)); // Idle immediately after Shutdown()
}

#if defined(__linux__)
// Safe Eject as the unprivileged appliance user: umount2 fails with EPERM, so the bridge asks the
// root eject helper through its FIFO and waits for the mount point to go away.
namespace {
struct EjectHelperFixture {
    std::string dir;        // Scratch directory holding the FIFO and the fake mount point
    std::string fifo;
    std::string mount;
    EjectHelperFixture() {
        char tmpl[] = "/tmp/dosbox_kiosk_eject_XXXXXX";
        const char* made = mkdtemp(tmpl);
        dir = made ? made : "";
        fifo = dir + "/kiosk-eject";
        mount = dir + "/USB_STICK";
    }
    ~EjectHelperFixture() { // Also runs when an ASSERT ends the test early
        KioskUsbBridge::GetInstance().SetPrivilegedUnmountForTest("", 0, nullptr);
        KioskUsbBridge::GetInstance().OnVolumeRemoved(mount);
        KioskUsbBridge::GetInstance().Shutdown();
        ::unlink(fifo.c_str());
        ::rmdir(mount.c_str());
        ::rmdir(dir.c_str());
    }
    // Mounts the fake volume and makes umount2 report EPERM, as it does for a non-root process
    bool Setup(bool with_fifo, uint32_t timeout_ms) {
        if (dir.empty() || ::mkdir(mount.c_str(), 0755) != 0) return false;
        if (with_fifo && ::mkfifo(fifo.c_str(), 0600) != 0) return false;
        KioskUsbBridge::GetInstance().SetPrivilegedUnmountForTest(
            fifo, timeout_ms, [](const char*) { return EPERM; });
        return KioskUsbBridge::GetInstance().OnVolumeMounted(mount, "USB_STICK", false);
    }
    bool VolumeActive() const {
        for (const UsbVolumeInfo& v : KioskUsbBridge::GetInstance().GetActiveVolumes()) {
            if (v.mount_path == KioskUsbBridge::NormalizeMountPath(mount)) return true;
        }
        return false;
    }
};

// Plays the root helper on a FIFO reader the caller opened (O_RDONLY | O_NONBLOCK) before
// starting the eject, so the bridge always finds a reader: reads one request line (giving up
// after 5 s, so a bridge that never writes fails the test instead of hanging it), then
// optionally "unmounts" (removes the mount point). Closes fd.
std::string ServeOneEjectRequest(int fd, const std::string& mount, bool unmount) {
    if (fd < 0) return "";
    std::string line;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
        pollfd pfd = {fd, POLLIN, 0};
        if (::poll(&pfd, 1, 50) <= 0 || !(pfd.revents & POLLIN)) continue;
        char c = 0;
        const ssize_t n = ::read(fd, &c, 1);
        if (n == 1 && c == '\n') break;
        if (n == 1) line.push_back(c);
    }
    ::close(fd);
    if (unmount) ::rmdir(mount.c_str());
    return line;
}
} // namespace

TEST(KioskUsbBridgeTest, UnprivilegedEjectAsksTheRootHelperAndSucceedsWhenTheMountGoes) {
    ASSERT_TRUE(KioskDatabase::GetInstance().Open(":memory:"));
    KioskUsbBridge& bridge = KioskUsbBridge::GetInstance();
    ASSERT_TRUE(bridge.Initialize("", false));
    EjectHelperFixture fx;
    ASSERT_TRUE(fx.Setup(true, 5000));
    ASSERT_TRUE(fx.VolumeActive());

    std::string request;
    const int reader = ::open(fx.fifo.c_str(), O_RDONLY | O_NONBLOCK);
    ASSERT_GE(reader, 0);
    std::thread helper([&]() { request = ServeOneEjectRequest(reader, fx.mount, true); });
    const bool ejected = bridge.SafeUnmountDevice(fx.mount);
    helper.join();

    EXPECT_TRUE(ejected);
    EXPECT_EQ(KioskUsbBridge::NormalizeMountPath(fx.mount), request);
    EXPECT_FALSE(fx.VolumeActive());
    bridge.Shutdown();
}

TEST(KioskUsbBridgeTest, UnprivilegedEjectWithoutTheHelperKeepsTheVolume) {
    ASSERT_TRUE(KioskDatabase::GetInstance().Open(":memory:"));
    KioskUsbBridge& bridge = KioskUsbBridge::GetInstance();
    ASSERT_TRUE(bridge.Initialize("", false));
    EjectHelperFixture fx;
    ASSERT_TRUE(fx.Setup(false, 300)); // No FIFO: the helper is not running (retried until the timeout)

    EXPECT_FALSE(bridge.SafeUnmountDevice(fx.mount));
    EXPECT_TRUE(fx.VolumeActive());
    bridge.Shutdown();
}

TEST(KioskUsbBridgeTest, UnprivilegedEjectTimesOutWhenTheHelperLeavesTheMount) {
    ASSERT_TRUE(KioskDatabase::GetInstance().Open(":memory:"));
    KioskUsbBridge& bridge = KioskUsbBridge::GetInstance();
    ASSERT_TRUE(bridge.Initialize("", false));
    EjectHelperFixture fx;
    ASSERT_TRUE(fx.Setup(true, 300));

    std::string request;
    const int reader = ::open(fx.fifo.c_str(), O_RDONLY | O_NONBLOCK);
    ASSERT_GE(reader, 0);
    std::thread helper([&]() { request = ServeOneEjectRequest(reader, fx.mount, false); }); // Busy
    const bool ejected = bridge.SafeUnmountDevice(fx.mount);
    helper.join();

    EXPECT_FALSE(ejected);
    EXPECT_EQ(KioskUsbBridge::NormalizeMountPath(fx.mount), request);
    EXPECT_TRUE(fx.VolumeActive());
    bridge.Shutdown();
}
#endif

TEST(KioskFrontendTest, NoticesFromWorkerThreadsAreQueuedAndBounded) {
    std::vector<KioskNotice> drained;
    KioskNotices::TakeAll(drained); // Start from an empty queue
    std::thread worker([]() {
        for (int i = 0; i < 40; ++i) {
            KioskNotices::Post("notice " + std::to_string(i), 1.5f);
        }
        KioskNotices::Post("", 1.0f); // Empty messages are ignored
    });
    worker.join();
    ASSERT_TRUE(KioskNotices::TakeAll(drained));
    ASSERT_EQ(16u, drained.size()); // Only the newest are kept while nothing drains the queue
    EXPECT_EQ("notice 24", drained.front().message);
    EXPECT_EQ("notice 39", drained.back().message);
    EXPECT_FLOAT_EQ(1.5f, drained.back().duration_sec);
    EXPECT_FALSE(KioskNotices::TakeAll(drained));
    EXPECT_TRUE(drained.empty());
}

// ----------------------------------------------------------------------------
// Phase 9 step 3d-3: one background job worker; imports and scans off the UI thread
// ----------------------------------------------------------------------------

namespace {

// Declare after the locals a test's jobs write to: on every exit (including a failed ASSERT)
// it opens the test's gate, then joins the worker, so no job outlives those locals.
struct JobWorkerTestGuard {
    std::shared_ptr<std::atomic<bool> > gate;
    ~JobWorkerTestGuard() {
        if (gate) gate->store(true);
        KioskJobWorker::GetInstance().Shutdown();
    }
};

std::shared_ptr<std::atomic<bool> > MakeJobGate() {
    return std::make_shared<std::atomic<bool> >(false);
}

std::function<void()> HoldUntilOpened(const std::shared_ptr<std::atomic<bool> >& gate) {
    return [gate]() {
        while (!gate->load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    };
}

// Polls cond every millisecond for up to timeout_ms; true once it holds
template <typename Cond>
bool WaitUntil(Cond cond, int timeout_ms) {
    for (int i = 0; i < timeout_ms; ++i) {
        if (cond()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return cond();
}

} // anonymous namespace

TEST(KioskJobWorkerTest, RunsJobsInOrderOnOneThreadAndDrainsOnShutdown) {
    KioskJobWorker& worker = KioskJobWorker::GetInstance();
    worker.Shutdown(); // Start from a clean worker

    std::mutex order_mutex;
    std::vector<int> order;
    std::vector<std::thread::id> thread_ids;
    bool after_throw = false;
    std::shared_ptr<std::atomic<bool> > restart_ran = std::make_shared<std::atomic<bool> >(false);
    JobWorkerTestGuard guard; // After the locals the jobs write to: joins the worker on any exit
    const std::thread::id main_id = std::this_thread::get_id();
    for (int i = 0; i < 6; ++i) {
        ASSERT_TRUE(worker.Submit("order " + std::to_string(i), [i, &order_mutex, &order, &thread_ids]() {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            std::lock_guard<std::mutex> lock(order_mutex);
            order.push_back(i);
            thread_ids.push_back(std::this_thread::get_id());
        }));
    }
    // A throwing job is logged and swallowed; the worker keeps going
    ASSERT_TRUE(worker.Submit("throws", []() { throw std::runtime_error("boom"); }));
    ASSERT_TRUE(worker.Submit("after throw", [&after_throw]() { after_throw = true; }));

    // Shutdown runs everything still queued before joining (imports are never abandoned)
    worker.Shutdown();
    EXPECT_TRUE(worker.IsIdle());
    ASSERT_EQ(6u, order.size());
    for (int i = 0; i < 6; ++i) {
        EXPECT_EQ(i, order[static_cast<size_t>(i)]);
        EXPECT_EQ(thread_ids[0], thread_ids[static_cast<size_t>(i)]);
    }
    EXPECT_NE(main_id, thread_ids[0]);
    EXPECT_TRUE(after_throw);

    // Submit after Shutdown starts a fresh worker (shared-owned result: safe even on timeout)
    ASSERT_TRUE(worker.Submit("restart", [restart_ran]() { restart_ran->store(true); }));
    ASSERT_TRUE(worker.WaitForIdle(5000));
    EXPECT_TRUE(restart_ran->load());
}

TEST(KioskLibraryServiceTest, MachineScanRunsOnTheJobWorkerAndReportsOnce) {
    KioskJobWorker::GetInstance().Shutdown();
    ASSERT_TRUE(KioskDatabase::GetInstance().Open(":memory:"));
    const std::string hdd_path = KioskHost::GetSessionDispatchImagePath() + ".svc_scan.img";
    ASSERT_TRUE(WriteSyntheticFat16HddImage(hdd_path));
    // The same image spelled differently ("<dir>/./<file>"): one image identity, two strings
    const size_t sep = hdd_path.find_last_of("/\\");
    ASSERT_NE(std::string::npos, sep);
    const std::string hdd_alias = hdd_path.substr(0, sep + 1) + "." + hdd_path[sep] + hdd_path.substr(sep + 1);
    ASSERT_NE(hdd_path, hdd_alias);
    ASSERT_TRUE(KioskFileSectorDevice::IsSameImage(hdd_path, hdd_alias));

    MachineRecord mach;
    mach.id = "mach-svc-scan";
    mach.display_name = "Service Scan Rig";
    mach.archetype_id = KioskArchetypes::DX2_486;
    mach.archetype_tier = 4;
    mach.boot_mode = BootMode::REAL_HDD_BOOT;
    mach.primary_hdd_path = hdd_path;
    ASSERT_TRUE(KioskDatabase::GetInstance().InsertMachine(mach));
    // A second machine booting the same image: the scan of the first must block its launch too
    MachineRecord twin = mach;
    twin.id = "mach-svc-scan-twin";
    twin.display_name = "Twin Rig";
    twin.primary_hdd_path = hdd_alias;
    ASSERT_TRUE(KioskDatabase::GetInstance().InsertMachine(twin));
    CatalogItemRecord twin_item;
    twin_item.id = "item-svc-scan-twin";
    twin_item.machine_id = twin.id;
    twin_item.title = "Twin Game";
    twin_item.item_type = "GAME";
    twin_item.launch_mechanism = LaunchMechanism::DOS_AUTOEXEC_INJECT;
    twin_item.guest_working_dir = "C:\\GAME";
    twin_item.guest_executable = "GAME.EXE";
    ASSERT_TRUE(KioskDatabase::GetInstance().InsertCatalogItem(twin_item));

    KioskLibraryService& svc = KioskLibraryService::GetInstance();
    MachineScanResult stale;
    svc.TakeScanResult(stale); // Nothing pending from earlier tests

    // Hold the worker so the scan is observably queued; a second scan is refused meanwhile.
    std::shared_ptr<std::atomic<bool> > gate = MakeJobGate();
    JobWorkerTestGuard guard{gate}; // Opens the gate and joins the worker on any exit
    ASSERT_TRUE(KioskJobWorker::GetInstance().Submit("gate", HoldUntilOpened(gate)));
    ASSERT_TRUE(svc.StartMachineScan(mach.id, mach.display_name));
    EXPECT_TRUE(svc.IsScanInFlight());
    EXPECT_FALSE(svc.IsScanRunning()); // Queued behind the gate
    EXPECT_EQ(mach.id, svc.GetScanningMachineId());
    EXPECT_TRUE(svc.IsScanTargetingImage(hdd_alias));
    EXPECT_FALSE(svc.StartMachineScan(mach.id, mach.display_name));
    MachineScanResult early;
    EXPECT_FALSE(svc.TakeScanResult(early));

    // While the scan is in flight, launching onto that image is refused (the scan does not
    // exclude the guest pin), whichever machine boots it, and the user is told why
    KioskManager& mgr = KioskManager::GetInstance();
    mgr.SetKioskModeActive(true);
    ASSERT_TRUE(mgr.Initialize("", "")); // Keeps the open :memory: DB
    ASSERT_TRUE(mgr.RequestLaunchMachine(mach.id));
    std::vector<KioskNotice> notices;
    KioskNotices::TakeAll(notices);
    std::string conf;
    EXPECT_FALSE(mgr.SynthesizeAndPrepareLaunch(conf));
    EXPECT_EQ(KioskState::STATE_SHELL_INTERACTIVE, mgr.GetState());
    ASSERT_TRUE(KioskNotices::TakeAll(notices));
    EXPECT_NE(std::string::npos, notices.back().message.find("software scan"));

    ASSERT_TRUE(mgr.RequestLaunchItem(twin_item.id));
    EXPECT_FALSE(mgr.SynthesizeAndPrepareLaunch(conf));
    EXPECT_EQ(KioskState::STATE_SHELL_INTERACTIVE, mgr.GetState());
    CatalogItemRecord twin_after;
    ASSERT_TRUE(KioskDatabase::GetInstance().GetItem(twin_item.id, twin_after));
    EXPECT_EQ(0, twin_after.play_count); // A refused launch is not counted as played
    gate->store(true);

    ASSERT_TRUE(KioskJobWorker::GetInstance().WaitForIdle(10000));
    MachineScanResult done;
    ASSERT_TRUE(svc.TakeScanResult(done));
    EXPECT_TRUE(done.success);
    EXPECT_EQ(mach.id, done.machine_id);
    EXPECT_EQ(2, done.summary.newly_inserted);
    EXPECT_EQ(0u, KioskLibraryService::DescribeScanResult(done).find("Scanned 'Service Scan Rig': +2 new titles"));
    EXPECT_FALSE(svc.IsScanInFlight());
    EXPECT_FALSE(svc.IsScanTargetingImage(hdd_path));
    EXPECT_FALSE(svc.TakeScanResult(done)); // Reported exactly once
    EXPECT_EQ(2u, KioskDatabase::GetInstance().GetItemsForMachine(mach.id).size());

    // A rescan finds the same titles; the description says so
    ASSERT_TRUE(svc.StartMachineScan(mach.id, mach.display_name));
    ASSERT_TRUE(KioskJobWorker::GetInstance().WaitForIdle(10000));
    ASSERT_TRUE(svc.TakeScanResult(done));
    EXPECT_EQ("Scanned 'Service Scan Rig': all 2 titles already cataloged", KioskLibraryService::DescribeScanResult(done));

    MachineScanResult failed;
    failed.machine_name = "Broken";
    failed.summary.error_message = "no such machine";
    EXPECT_EQ("Scan failed: no such machine", KioskLibraryService::DescribeScanResult(failed));

    // A guest-pinned image is never scanned (its writes would tear our reads), even when the
    // pin was taken through the other machine's spelling of the path
    ASSERT_TRUE(KioskFileSectorDevice::PinForGuestSession(hdd_alias));
    ASSERT_TRUE(KioskFileSectorDevice::IsPinnedForGuestSession(hdd_path));
    ASSERT_TRUE(svc.StartMachineScan(mach.id, mach.display_name));
    ASSERT_TRUE(KioskJobWorker::GetInstance().WaitForIdle(10000));
    ASSERT_TRUE(svc.TakeScanResult(done));
    EXPECT_FALSE(done.success);
    EXPECT_EQ("Scan failed: the machine is running a session", KioskLibraryService::DescribeScanResult(done));
    KioskFileSectorDevice::ReleaseGuestSessionPin();
    EXPECT_FALSE(KioskFileSectorDevice::IsPinnedForGuestSession(hdd_path));

    mgr.Shutdown(); // Drains the worker, resets the service, closes the DB
    KioskTestRemove(hdd_path.c_str());
}

TEST(KioskJobWorkerTest, ShutdownDropsQueuedScansButFinishesImports) {
    KioskJobWorker& worker = KioskJobWorker::GetInstance();
    worker.Shutdown();
    std::shared_ptr<std::atomic<bool> > scan_ran = std::make_shared<std::atomic<bool> >(false);
    std::shared_ptr<std::atomic<bool> > import_ran = std::make_shared<std::atomic<bool> >(false);
    std::shared_ptr<std::atomic<bool> > gate = MakeJobGate();
    JobWorkerTestGuard guard{gate};
    ASSERT_TRUE(worker.Submit("gate", HoldUntilOpened(gate)));
    ASSERT_TRUE(worker.Submit("scan", [scan_ran]() { scan_ran->store(true); }, KioskJobWorker::JobKind::DROPPABLE));
    ASSERT_TRUE(worker.Submit("import", [import_ran]() { import_ran->store(true); }, KioskJobWorker::JobKind::MUST_FINISH));
    const uint64_t dropped_before = worker.GetDroppedJobCount();
    // Open the gate only once Shutdown() has dropped the queued scan (bounded, so a broken
    // drop still releases the gate and fails the assertions instead of hanging)
    std::thread releaser([gate, dropped_before]() {
        WaitUntil([dropped_before]() { return KioskJobWorker::GetInstance().GetDroppedJobCount() > dropped_before; }, 10000);
        gate->store(true);
    });
    worker.Shutdown(); // The gate keeps the worker busy until the scan is dropped
    releaser.join();
    EXPECT_FALSE(scan_ran->load());
    EXPECT_TRUE(import_ran->load());
    EXPECT_EQ(dropped_before + 1, worker.GetDroppedJobCount());

    // The service forgets dropped work, so the buttons do not stay disabled
    KioskLibraryService::GetInstance().Reset();
    EXPECT_FALSE(KioskLibraryService::GetInstance().IsScanInFlight());
    EXPECT_FALSE(KioskLibraryService::GetInstance().IsImportInFlight());
}

TEST(KioskLibraryServiceTest, ImportFailureIsReportedThroughTheService) {
    KioskLibraryService& svc = KioskLibraryService::GetInstance();
    IngestResult stale;
    svc.TakeImportResult(stale);
    JobWorkerTestGuard guard;

    IngestOptions opts;
    opts.source_path = KioskHost::GetSessionDispatchImagePath() + ".missing_archive.zip";
    KioskTestRemove(opts.source_path.c_str());
    ASSERT_TRUE(svc.StartImport(opts));
    EXPECT_TRUE(svc.IsImportInFlight());
    EXPECT_FALSE(svc.StartImport(opts)); // One import at a time
    ASSERT_TRUE(KioskJobWorker::GetInstance().WaitForIdle(10000));
    IngestResult res;
    ASSERT_TRUE(svc.TakeImportResult(res));
    EXPECT_FALSE(res.success);
    EXPECT_FALSE(res.error_message.empty());
    EXPECT_FALSE(svc.IsImportInFlight());
}

TEST(KioskLibraryServiceTest, ManagerShutdownDrainsQueuedJobsBeforeTheDbCloses) {
    KioskManager& mgr = KioskManager::GetInstance();
    mgr.SetKioskModeActive(true);
    ASSERT_TRUE(mgr.Initialize(":memory:", ""));
    struct JobObservation {
        std::atomic<bool> ran{false};
        std::atomic<bool> db_open{false};
        std::atomic<bool> during_shutdown{false};
    };
    std::shared_ptr<JobObservation> seen = std::make_shared<JobObservation>();
    std::shared_ptr<std::atomic<bool> > gate = MakeJobGate();
    JobWorkerTestGuard guard{gate};
    ASSERT_TRUE(KioskJobWorker::GetInstance().Submit("gate", HoldUntilOpened(gate)));
    ASSERT_TRUE(KioskJobWorker::GetInstance().Submit("needs db", [seen]() {
        seen->during_shutdown.store(KioskJobWorker::GetInstance().IsStopping());
        seen->db_open.store(KioskDatabase::GetInstance().IsOpen());
        seen->ran.store(true);
    }));
    // Hold the gate until the manager's Shutdown() has started draining, so "needs db" can
    // only run inside that drain (bounded: a broken drain still releases the gate)
    std::thread releaser([gate]() {
        WaitUntil([]() { return KioskJobWorker::GetInstance().IsStopping(); }, 10000);
        gate->store(true);
    });
    mgr.Shutdown(); // Blocks until both jobs ran, then closes the DB
    releaser.join();
    EXPECT_TRUE(seen->ran.load());
    EXPECT_TRUE(seen->during_shutdown.load());
    EXPECT_TRUE(seen->db_open.load());
    EXPECT_TRUE(KioskJobWorker::GetInstance().IsIdle());
    EXPECT_FALSE(KioskDatabase::GetInstance().IsOpen());
}

TEST(KioskToastQueueTest, QueuedToastsWaitTheirTurnAndShowToastStillReplaces) {
    KioskUI& ui = KioskUI::GetInstance();
    ui.TickToasts(1000.0f); // Expire anything left by earlier tests
    ui.TickToasts(1000.0f);
    ui.TickToasts(1000.0f);
    ui.TickToasts(1000.0f);
    ui.TickToasts(1000.0f);
    ASSERT_EQ("", ui.GetActiveToastMessage());

    ui.QueueToast("first", 1.0f); // Nothing showing: shows at once
    EXPECT_EQ("first", ui.GetActiveToastMessage());
    ui.QueueToast("second", 2.0f);
    EXPECT_EQ("first", ui.GetActiveToastMessage()); // Queued, not replacing
    ui.TickToasts(0.5f);
    EXPECT_EQ("first", ui.GetActiveToastMessage());
    ui.TickToasts(0.6f);
    EXPECT_EQ("second", ui.GetActiveToastMessage());
    ui.TickToasts(2.1f);
    EXPECT_EQ("", ui.GetActiveToastMessage());

    // Bounded: with one toast showing, only the newest kMaxQueuedToasts (4) wait
    ui.QueueToast("showing", 1.0f);
    for (int i = 0; i < 6; ++i) {
        ui.QueueToast("queued " + std::to_string(i), 1.0f);
    }
    std::vector<std::string> shown;
    for (int i = 0; i < 8; ++i) {
        shown.push_back(ui.GetActiveToastMessage());
        ui.TickToasts(1.1f);
    }
    const std::vector<std::string> expected = {"showing", "queued 2", "queued 3", "queued 4", "queued 5", "", "", ""};
    EXPECT_EQ(expected, shown);

    // Direct feedback still replaces the current toast immediately
    ui.ShowToast("old", 5.0f);
    ui.ShowToast("new", 5.0f);
    EXPECT_EQ("new", ui.GetActiveToastMessage());
    ui.TickToasts(10.0f);
}

// A startup notice (the in-memory fallback warning) must survive a later notice posted before
// the first frame (a USB scan result), and must be drawn on the countdown screen, which is all
// an unattended start shows before it boots.
// A claim belongs to its queued toast: when that toast is dropped (here by an interruption with
// the same text) the claim goes with it, and never suppresses a later toast with the same text
TEST(KioskToastQueueTest, ClaimTravelsWithItsToast) {
    KioskUI& ui = KioskUI::GetInstance();
    for (int t = 0; t < 6; ++t) ui.TickToasts(1000.0f);
    ASSERT_EQ("", ui.GetActiveToastMessage());
    int claims = 0;
    ui.QueueToast("first", 1.0f);
    ASSERT_TRUE(ui.QueueToast("same text", 1.0f, [&claims]() { ++claims; return false; }));
    ui.InterruptToast("same text", 1.0f); // Drops the queued copy, and its claim
    ui.TickToasts(1.1f);                 // The interruption ends; "first" resumes
    EXPECT_EQ("first", ui.GetActiveToastMessage());
    ui.QueueToast("same text", 1.0f);    // No claim this time
    ui.TickToasts(1.1f);
    EXPECT_EQ("same text", ui.GetActiveToastMessage()) << "a dropped toast's claim suppressed a later one";
    EXPECT_EQ(0, claims);
    for (int t = 0; t < 6; ++t) ui.TickToasts(1000.0f);
}

// A full queue drops its oldest ordinary toast, never one with a claim (a once-per-boot notice
// dropped unseen would not come back this boot)
TEST(KioskToastQueueTest, AFullQueueKeepsAToastWithAClaim) {
    KioskUI& ui = KioskUI::GetInstance();
    for (int t = 0; t < 6; ++t) ui.TickToasts(1000.0f);
    ASSERT_EQ("", ui.GetActiveToastMessage());
    int claims = 0;
    ui.QueueToast("Library restored from the last backup", 5.0f);
    ASSERT_TRUE(ui.QueueToast("Data partition repaired", 5.0f, [&claims]() { ++claims; return true; }));
    for (int i = 0; i < 6; ++i) ui.QueueToast("Mounted USB drive " + std::to_string(i), 3.0f);
    bool seen = false;
    for (int t = 0; t < 8 && !seen; ++t) {
        ui.TickToasts(5.1f);
        seen = ui.GetActiveToastMessage() == "Data partition repaired";
    }
    EXPECT_TRUE(seen) << "the toast with a claim was evicted from the full queue";
    for (int t = 0; t < 8; ++t) ui.TickToasts(1000.0f);

    // Every waiting toast has a claim: an ordinary newcomer is the one dropped
    ui.QueueToast("showing", 5.0f);
    for (int i = 0; i < 4; ++i) {
        ASSERT_TRUE(ui.QueueToast("claimed " + std::to_string(i), 5.0f, [&claims]() { ++claims; return true; }));
    }
    EXPECT_FALSE(ui.QueueToast("ordinary", 5.0f)) << "a claimed toast was dropped for an ordinary one";
    int claimed_seen = 0;
    for (int t = 0; t < 8; ++t) {
        ui.TickToasts(5.1f);
        if (ui.GetActiveToastMessage().compare(0, 8, "claimed ") == 0) ++claimed_seen;
    }
    EXPECT_EQ(claimed_seen, 4);
    EXPECT_EQ(claims, 0) << "claims run only when a toast is drawn";
    for (int t = 0; t < 8; ++t) ui.TickToasts(1000.0f);
}

TEST(KioskToastQueueTest, StartupNoticesQueueAndShowDuringCountdown) {
    ASSERT_TRUE(KioskDatabase::GetInstance().Open(":memory:"));
    KioskManager::GetInstance().Initialize("", "");
    KioskUI& ui = KioskUI::GetInstance();
    ASSERT_TRUE(ui.InitializeContext());
    std::vector<KioskNotice> drained;
    KioskNotices::TakeAll(drained);
    for (int i = 0; i < 6; ++i) ui.TickToasts(1000.0f); // Expire anything left by earlier tests
    ASSERT_EQ("", ui.GetActiveToastMessage());

    KioskNotices::Post("Library unavailable: file is locked. Changes won't be saved.", 12.0f);
    KioskNotices::Post("Mounted USB drive E:", 3.5f);
    ui.NewFrame();
    EXPECT_EQ("Library unavailable: file is locked. Changes won't be saved.", ui.GetActiveToastMessage());
    ui.RenderCountdownBanner(12.5f);
    ImGuiWindow* toast = ImGui::FindWindowByName("##KioskToast");
    EXPECT_TRUE(toast != nullptr && toast->Active); // Drawn on the countdown screen
    ui.RenderFrame();

    ui.TickToasts(12.1f);
    EXPECT_EQ("Mounted USB drive E:", ui.GetActiveToastMessage()); // Then the later notice
    ui.TickToasts(10.0f);
    EXPECT_EQ("", ui.GetActiveToastMessage());

    // A refused launch (PostNow) answers the press at once; the toast it interrupted resumes
    // after it, and pressing again does not stack copies
    ui.ShowToast("Added to Favorites", 3.0f);
    const std::string refusal = "Disk image is busy (an import may be running). Try again shortly.";
    KioskNotices::PostNow(refusal, 4.0f);
    ui.NewFrame();
    ui.RenderFrame();
    EXPECT_EQ(refusal, ui.GetActiveToastMessage());
    KioskNotices::PostNow(refusal, 4.0f);
    KioskNotices::Post(refusal, 4.0f);
    ui.NewFrame();
    ui.RenderFrame();
    EXPECT_EQ(refusal, ui.GetActiveToastMessage());
    ui.TickToasts(4.1f);
    EXPECT_EQ("Added to Favorites", ui.GetActiveToastMessage());
    ui.TickToasts(3.1f);
    EXPECT_EQ("", ui.GetActiveToastMessage()); // No second copy of the refusal

    // Refusals A, B, A over a favourites toast: the last A shows, then favourites resumes once;
    // neither refusal comes back stale
    const std::string scan = "A software scan of this disk image is running. Try again when it finishes.";
    ui.ShowToast("Added to Favorites", 3.0f);
    ui.QueueToast(refusal, 4.0f); // A copy already waiting in the ordinary queue
    ui.InterruptToast(refusal, 4.0f);
    ui.InterruptToast(scan, 4.0f);
    ui.InterruptToast(refusal, 4.0f);
    std::vector<std::string> shown;
    for (int i = 0; i < 4; ++i) {
        shown.push_back(ui.GetActiveToastMessage());
        ui.TickToasts(4.1f);
    }
    EXPECT_EQ((std::vector<std::string>{refusal, "Added to Favorites", "", ""}), shown);

    // The interrupted toast resumes even when ordinary notices fill the queue behind it
    ui.ShowToast("Added to Favorites", 3.0f);
    for (int i = 0; i < 4; ++i) ui.QueueToast("usb " + std::to_string(i), 1.0f);
    ui.InterruptToast(refusal, 4.0f);
    ui.QueueToast("usb 4", 1.0f); // Trims the oldest ordinary notice, not the interrupted one
    shown.clear();
    for (int i = 0; i < 7; ++i) {
        shown.push_back(ui.GetActiveToastMessage());
        ui.TickToasts(4.1f);
    }
    EXPECT_EQ((std::vector<std::string>{refusal, "Added to Favorites", "usb 1", "usb 2", "usb 3", "usb 4", ""}), shown);

    // Direct feedback that replaces an interruption supersedes the toast it was holding back:
    // "Added" must not return after "Removed"
    ui.ShowToast("Added to Favorites", 3.0f);
    ui.InterruptToast(refusal, 4.0f);
    ui.ShowToast("Removed from Favorites", 3.0f);
    shown.clear();
    for (int i = 0; i < 3; ++i) {
        shown.push_back(ui.GetActiveToastMessage());
        ui.TickToasts(4.1f);
    }
    EXPECT_EQ((std::vector<std::string>{"Removed from Favorites", "", ""}), shown);

    KioskManager::GetInstance().Shutdown();
    KioskDatabase::GetInstance().Close();
}

TEST(KioskToastQueueTest, BackgroundJobResultsNeverReplaceEachOther) {
    KioskJobWorker::GetInstance().Shutdown();
    ASSERT_TRUE(KioskDatabase::GetInstance().Open(":memory:"));
    KioskLibraryService& svc = KioskLibraryService::GetInstance();
    svc.Reset();
    KioskUI& ui = KioskUI::GetInstance();
    ViewCarousel& carousel = ViewCarousel::GetInstance();
    for (int i = 0; i < 6; ++i) ui.TickToasts(1000.0f);
    JobWorkerTestGuard guard;

    MachineRecord diskless; // Scans fail fast: no HDD configured
    diskless.id = "mach-toast-diskless";
    diskless.display_name = "Diskless Rig";
    diskless.archetype_id = KioskArchetypes::DX2_486;
    diskless.archetype_tier = 4;
    diskless.boot_mode = BootMode::REAL_HDD_BOOT;
    ASSERT_TRUE(KioskDatabase::GetInstance().InsertMachine(diskless));
    IngestOptions missing;
    missing.source_path = KioskHost::GetSessionDispatchImagePath() + ".toast_missing.zip";
    KioskTestRemove(missing.source_path.c_str());

    // 1. Both finish before the same poll: one toast carries both outcomes, and it waits
    //    behind a toast that is already showing instead of replacing it
    ASSERT_TRUE(svc.StartImport(missing));
    ASSERT_TRUE(svc.StartMachineScan(diskless.id, diskless.display_name));
    ASSERT_TRUE(KioskJobWorker::GetInstance().WaitForIdle(10000));
    ui.ShowToast("already showing", 1.0f);
    carousel.PollBackgroundJobs();
    EXPECT_EQ("already showing", ui.GetActiveToastMessage());
    ui.TickToasts(1.1f);
    const std::string combined = ui.GetActiveToastMessage();
    EXPECT_EQ(0u, combined.find("Import failed: "));
    EXPECT_NE(std::string::npos, combined.find("\nScan failed: the machine has no primary HDD image configured"));
    for (int i = 0; i < 4; ++i) ui.TickToasts(1000.0f);

    // 2. They finish a frame apart: the later result queues behind the earlier one
    ASSERT_TRUE(svc.StartImport(missing));
    ASSERT_TRUE(KioskJobWorker::GetInstance().WaitForIdle(10000));
    carousel.PollBackgroundJobs();
    EXPECT_EQ(0u, ui.GetActiveToastMessage().find("Import failed: "));
    ASSERT_TRUE(svc.StartMachineScan(diskless.id, diskless.display_name));
    ASSERT_TRUE(KioskJobWorker::GetInstance().WaitForIdle(10000));
    carousel.PollBackgroundJobs();
    EXPECT_EQ(0u, ui.GetActiveToastMessage().find("Import failed: ")); // Not replaced
    ui.TickToasts(4.1f);
    EXPECT_EQ("Scan failed: the machine has no primary HDD image configured", ui.GetActiveToastMessage());
    for (int i = 0; i < 4; ++i) ui.TickToasts(1000.0f);

    carousel.PollBackgroundJobs(); // Nothing left: no new toast
    EXPECT_EQ("", ui.GetActiveToastMessage());
    KioskDatabase::GetInstance().Close();
}

TEST(KioskCrawlerTest, ScanRefusesAMachineWhoseDiskChangedAfterTheRequest) {
    ASSERT_TRUE(KioskDatabase::GetInstance().Open(":memory:"));
    const std::string hdd_path = KioskHost::GetSessionDispatchImagePath() + ".expect_scan.img";
    ASSERT_TRUE(WriteSyntheticFat16HddImage(hdd_path));
    const size_t sep = hdd_path.find_last_of("/\\");
    ASSERT_NE(std::string::npos, sep);
    const std::string hdd_alias = hdd_path.substr(0, sep + 1) + "." + hdd_path[sep] + hdd_path.substr(sep + 1);

    MachineRecord mach;
    mach.id = "mach-expect-scan";
    mach.display_name = "Expect Rig";
    mach.archetype_id = KioskArchetypes::DX2_486;
    mach.archetype_tier = 4;
    mach.boot_mode = BootMode::REAL_HDD_BOOT;
    mach.primary_hdd_path = hdd_path;
    ASSERT_TRUE(KioskDatabase::GetInstance().InsertMachine(mach));

    // The guarded image no longer matches the machine's disk: nothing is read or cataloged
    ImageCrawler::CrawlSummary summary;
    EXPECT_FALSE(ImageCrawler::ScanAndCatalogMachine(KioskDatabase::GetInstance(), mach.id, "", summary, hdd_path + ".other.img"));
    EXPECT_EQ("the machine's disk image changed after the scan was requested", summary.error_message);
    EXPECT_EQ(0, summary.total_discovered);
    EXPECT_TRUE(KioskDatabase::GetInstance().GetItemsForMachine(mach.id).empty());

    // The same image under another spelling is accepted
    EXPECT_TRUE(ImageCrawler::ScanAndCatalogMachine(KioskDatabase::GetInstance(), mach.id, "", summary, hdd_alias));
    EXPECT_EQ(2, summary.newly_inserted);

    KioskTestRemove(hdd_path.c_str());
    KioskDatabase::GetInstance().Close();
}

// ----------------------------------------------------------------------------
// Database transactions: scans, import publication (Phase 9 part 14)
// ----------------------------------------------------------------------------
static MachineRecord KioskTxTestMachine(const std::string& id) {
    MachineRecord m;
    m.id = id;
    m.display_name = "Tx Rig " + id;
    m.archetype_id = KioskArchetypes::DX_386;
    m.archetype_tier = 3;
    return m;
}

TEST(KioskDbTransactionTest, RollbackUndoesItsWritesAndCommitKeepsThem) {
    KioskCore core;
    KioskDatabase& db = core.Context().db;
    ASSERT_TRUE(db.Open(":memory:"));
    MachineRecord found;
    {
        KioskDatabase::Transaction tx(db);
        ASSERT_TRUE(tx.IsActive());
        ASSERT_TRUE(db.InsertMachine(KioskTxTestMachine("tx-rolled-back")));
        EXPECT_TRUE(db.GetMachine("tx-rolled-back", found)); // Visible inside it
    } // Not committed
    EXPECT_FALSE(db.GetMachine("tx-rolled-back", found));

    const uint64_t gen_before = db.GetChangeGeneration();
    {
        KioskDatabase::Transaction tx(db);
        ASSERT_TRUE(db.InsertMachine(KioskTxTestMachine("tx-kept-1")));
        ASSERT_TRUE(db.InsertMachine(KioskTxTestMachine("tx-kept-2")));
        EXPECT_TRUE(tx.Commit());
        EXPECT_FALSE(tx.IsActive());
        EXPECT_FALSE(tx.Commit()); // Only once
    }
    EXPECT_TRUE(db.GetMachine("tx-kept-1", found));
    EXPECT_TRUE(db.GetMachine("tx-kept-2", found));
    EXPECT_GT(db.GetChangeGeneration(), gen_before);
    // No transaction is left open: a plain write after it commits on its own
    ASSERT_TRUE(db.InsertMachine(KioskTxTestMachine("tx-after")));
    {
        KioskDatabase::Transaction tx(db);
        EXPECT_TRUE(tx.IsActive());
    }
    EXPECT_TRUE(db.GetMachine("tx-after", found));
}

// Methods with transactions of their own still work inside one, as savepoints; an inner
// Transaction rolls back only its part
TEST(KioskDbTransactionTest, NestedTransactionsBecomeSavepoints) {
    KioskCore core;
    KioskDatabase& db = core.Context().db;
    ASSERT_TRUE(db.Open(":memory:"));
    MediaPoolRecord media;
    media.id = "tx-media";
    media.file_path = "/media/tx.img";
    media.media_type = "FLOPPY_35_1440K";
    media.label_title = "Tx Disk";
    ASSERT_TRUE(db.InsertMedia(media));

    MachineRecord found;
    {
        KioskDatabase::Transaction outer(db);
        ASSERT_TRUE(outer.IsActive());
        CaddyBindingRecord b;
        b.media_id = media.id;
        b.target_drive = "A";
        b.slot_order = 1;
        EXPECT_TRUE(db.InsertMachineWithBindings(KioskTxTestMachine("tx-with-bindings"), {b}));
        EXPECT_TRUE(db.AssignMediaGroupBatch({media.id}, "Tx Group"));
        {
            KioskDatabase::Transaction inner(db);
            ASSERT_TRUE(inner.IsActive());
            ASSERT_TRUE(db.InsertMachine(KioskTxTestMachine("tx-inner-dropped")));
        } // The inner part alone is undone
        {
            KioskDatabase::Transaction inner(db);
            ASSERT_TRUE(db.InsertMachine(KioskTxTestMachine("tx-inner-kept")));
            EXPECT_TRUE(inner.Commit());
        }
        EXPECT_TRUE(outer.IsActive());
        EXPECT_TRUE(outer.Commit());
    }
    EXPECT_TRUE(db.GetMachine("tx-with-bindings", found));
    EXPECT_EQ(db.GetCaddyBindingsForMachine("tx-with-bindings").size(), 1u);
    MediaPoolRecord m2;
    ASSERT_TRUE(db.GetMedia(media.id, m2));
    EXPECT_EQ(m2.media_group, "Tx Group");
    EXPECT_FALSE(db.GetMachine("tx-inner-dropped", found));
    EXPECT_TRUE(db.GetMachine("tx-inner-kept", found));

    // A rolled-back outer transaction takes its committed savepoints with it
    {
        KioskDatabase::Transaction outer(db);
        {
            KioskDatabase::Transaction inner(db);
            ASSERT_TRUE(db.InsertMachine(KioskTxTestMachine("tx-inner-then-outer-dropped")));
            EXPECT_TRUE(inner.Commit());
        }
    }
    EXPECT_FALSE(db.GetMachine("tx-inner-then-outer-dropped", found));
}

// The connection is shared: another thread's write waits for an open transaction instead of
// joining it, and is not rolled back with it
TEST(KioskDbTransactionTest, OtherThreadsWaitForAnOpenTransaction) {
    KioskCore core;
    KioskDatabase& db = core.Context().db;
    ASSERT_TRUE(db.Open(":memory:"));
    std::atomic<bool> other_done{false};
    std::atomic<bool> other_ok{false};
    std::thread other;
    {
        KioskDatabase::Transaction tx(db);
        ASSERT_TRUE(tx.IsActive());
        ASSERT_TRUE(db.InsertMachine(KioskTxTestMachine("tx-owner")));
        other = std::thread([&db, &other_done, &other_ok]() {
            other_ok = db.InsertMachine(KioskTxTestMachine("tx-other-thread"));
            other_done = true;
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        EXPECT_FALSE(other_done.load()) << "another thread wrote while the transaction was open";
    } // Rolled back
    other.join();
    EXPECT_TRUE(other_ok.load());
    MachineRecord found;
    EXPECT_TRUE(db.GetMachine("tx-other-thread", found)); // Its own write, kept
    EXPECT_FALSE(db.GetMachine("tx-owner", found));
}

// SQLite can roll the whole transaction back by itself (a full disk, an I/O error, here a
// RAISE(ROLLBACK) trigger). The transaction reports it and later writes are refused, rather
// than landing outside it one by one.
TEST(KioskDbTransactionTest, AnAutomaticRollbackIsReported) {
    KioskTestDbFile f("p14_autorollback");
    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(f.path));
    ASSERT_FALSE(db.IsFallbackInMemory());
    ASSERT_TRUE(KioskTestRawExec(f.path,
        "CREATE TRIGGER p14_rollback BEFORE INSERT ON machines WHEN NEW.id = 'tx-poison'"
        " BEGIN SELECT RAISE(ROLLBACK, 'test rollback'); END;"));
    MachineRecord found;
    {
        KioskDatabase::Transaction tx(db);
        ASSERT_TRUE(db.InsertMachine(KioskTxTestMachine("tx-before-poison")));
        EXPECT_FALSE(db.InsertMachine(KioskTxTestMachine("tx-poison")));
        EXPECT_FALSE(tx.IsActive());
        {
            KioskDatabase::Transaction inner(db); // Would run outside the lost transaction
            EXPECT_FALSE(inner.IsActive());
        }
        // A plain write would commit on its own and outlive the caller's failure path
        EXPECT_FALSE(db.InsertMachine(KioskTxTestMachine("tx-stray")));
        EXPECT_FALSE(tx.Commit());
        // Commit() ended it: a write now is a transaction of its own, and is kept
        EXPECT_TRUE(db.InsertMachine(KioskTxTestMachine("tx-after-failed-commit")));
    }
    EXPECT_FALSE(db.GetMachine("tx-before-poison", found));
    EXPECT_FALSE(db.GetMachine("tx-stray", found));
    EXPECT_TRUE(db.GetMachine("tx-after-failed-commit", found));
    // The connection is usable again
    {
        KioskDatabase::Transaction tx(db);
        ASSERT_TRUE(tx.IsActive());
        ASSERT_TRUE(db.InsertMachine(KioskTxTestMachine("tx-after-poison")));
        EXPECT_TRUE(tx.Commit());
    }
    EXPECT_TRUE(db.GetMachine("tx-after-poison", found));
}

// A transaction that wrote catalog rows only leaves the config generation alone: it resets the
// UI's unsaved settings draft. Undoing a config write moves it.
TEST(KioskDbTransactionTest, OnlyConfigWritesMoveTheConfigGeneration) {
    KioskCore core;
    KioskDatabase& db = core.Context().db;
    ASSERT_TRUE(db.Open(":memory:"));
    const uint64_t config_gen = db.GetConfigGeneration();
    {
        KioskDatabase::Transaction tx(db);
        ASSERT_TRUE(db.InsertMachine(KioskTxTestMachine("tx-catalog-only")));
        EXPECT_TRUE(tx.Commit());
    }
    {
        KioskDatabase::Transaction tx(db);
        ASSERT_TRUE(db.InsertMachine(KioskTxTestMachine("tx-catalog-rolled-back")));
    }
    EXPECT_EQ(db.GetConfigGeneration(), config_gen);

    KioskConfigRecord cfg;
    ASSERT_TRUE(db.GetConfig(cfg));
    const std::string saved_theme = cfg.theme_name;
    uint64_t during = 0;
    {
        KioskDatabase::Transaction tx(db);
        cfg.theme_name = "tx_theme";
        ASSERT_TRUE(db.UpdateConfig(cfg));
        during = db.GetConfigGeneration();
        EXPECT_GT(during, config_gen);
    } // Rolled back: the config readers saw is gone again
    EXPECT_GT(db.GetConfigGeneration(), during);
    ASSERT_TRUE(db.GetConfig(cfg));
    EXPECT_EQ(cfg.theme_name, saved_theme);
}

// Commit() releases the lock: the caller may then wait for a thread that reads the database
TEST(KioskDbTransactionTest, CommitReleasesTheLock) {
    KioskCore core;
    KioskDatabase& db = core.Context().db;
    ASSERT_TRUE(db.Open(":memory:"));
    std::unique_ptr<KioskDatabase::Transaction> tx(new KioskDatabase::Transaction(db));
    ASSERT_TRUE(db.InsertMachine(KioskTxTestMachine("tx-commit-unlock")));
    ASSERT_TRUE(tx->Commit());
    std::atomic<bool> read_done{false};
    std::thread reader([&db, &read_done]() {
        MachineRecord m;
        db.GetMachine("tx-commit-unlock", m);
        read_done = true;
    });
    for (int i = 0; i < 200 && !read_done.load(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    EXPECT_TRUE(read_done.load()) << "a reader waited for a committed transaction's object";
    tx.reset(); // Lets the reader finish either way, so the join cannot hang
    reader.join();
}

// A read-only catalog is refused before anything is deployed (Mode B's guest-disk write is not
// undone if publication then fails)
TEST(KioskDbTransactionTest, ImportStopsOnAReadOnlyCatalogBeforeDeploying) {
#if !defined(_WIN32)
    if (geteuid() == 0) {
        GTEST_SKIP() << "root ignores file permissions: the catalog opens writable";
    }
#endif
    KioskTestDbFile f("p14_readonly");
    const std::string base_tmp = KioskHost::GetSessionDispatchImagePath() + ".p14_ro_import";
    struct Cleanup {
        std::string zip, root;
        ~Cleanup() {
            KioskTestRemove(zip.c_str());
            kiosk_import::RemoveTreeRecursive(root);
        }
    } cleanup{base_tmp + ".zip", base_tmp + "_root"};
    std::vector<uint8_t> fake_exe(128, 0x90);
    fake_exe[0] = 'M'; fake_exe[1] = 'Z';
    std::vector<TestZipFileSpec> specs;
    specs.push_back({"ROG/ROG.EXE", fake_exe, true});
    ASSERT_TRUE(WriteSyntheticZipArchive(cleanup.zip, specs));

    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(f.path)); // Current schema, then made read-only
    EXPECT_TRUE(db.IsWritable());
    db.Close();
    KioskTestReadOnlyFile read_only(f.path);
    ASSERT_TRUE(db.Open(f.path));
    ASSERT_FALSE(db.IsFallbackInMemory());
    EXPECT_FALSE(db.IsWritable());

    IngestOptions opts;
    opts.source_path = cleanup.zip;
    opts.deploy_mode = IngestDeployMode::APPLIANCE_CONTAINER;
    opts.kiosk_data_root = cleanup.root;
    IngestResult res = ArchiveImporter::ImportArchive(db, opts);
    EXPECT_FALSE(res.success);
    EXPECT_NE(res.error_message.find("read-only"), std::string::npos) << res.error_message;
    EXPECT_TRUE(res.deployed_path.empty()); // Nothing was unpacked or deployed
    EXPECT_FALSE(kiosk_import::IsDirectory(cleanup.root + "/media_pool"));
    db.Close(); // Before the read-only guard makes the file writable again
}

static int KioskTestRawCount(const std::string& path, const char* sql) {
    sqlite3* raw = nullptr;
    sqlite3_stmt* st = nullptr;
    int n = -1;
    if (sqlite3_open(path.c_str(), &raw) == SQLITE_OK &&
        sqlite3_prepare_v2(raw, sql, -1, &st, nullptr) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW) {
        n = sqlite3_column_int(st, 0);
    }
    sqlite3_finalize(st);
    sqlite3_close(raw);
    return n;
}

// Committing the outer transaction while an inner one is still open is refused, and the outer
// one is rolled back when it goes: the connection is never left inside a transaction nobody
// ends (later plain writes would join it and never reach the file)
TEST(KioskDbTransactionTest, OuterCommitWhileInnerOpenIsRefused) {
    KioskTestDbFile f("p14_order");
    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(f.path));
    ASSERT_FALSE(db.IsFallbackInMemory());
    {
        std::unique_ptr<KioskDatabase::Transaction> outer(new KioskDatabase::Transaction(db));
        ASSERT_TRUE(db.InsertMachine(KioskTxTestMachine("tx-order-outer")));
        {
            KioskDatabase::Transaction inner(db);
            ASSERT_TRUE(db.InsertMachine(KioskTxTestMachine("tx-order-inner")));
            EXPECT_FALSE(outer->Commit());
            EXPECT_TRUE(outer->IsActive());
        }
    }
    MachineRecord found;
    EXPECT_FALSE(db.GetMachine("tx-order-outer", found));
    EXPECT_FALSE(db.GetMachine("tx-order-inner", found));
    // A plain write now reaches the file: another connection sees it
    ASSERT_TRUE(db.InsertMachine(KioskTxTestMachine("tx-order-after")));
    EXPECT_EQ(KioskTestRawCount(f.path, "SELECT COUNT(*) FROM machines WHERE id = 'tx-order-after';"), 1);
}

// A scan's titles are saved together: when the second insert takes the transaction down, the
// first is not left behind on its own
TEST(KioskDbTransactionTest, ScanSavesItsTitlesTogetherOrNotAtAll) {
    KioskTestDbFile f("p14_scan");
    const std::string hdd_path = KioskHost::GetSessionDispatchImagePath() + ".p14_scan.img";
    struct Cleanup {
        std::string file;
        ~Cleanup() { KioskTestRemove(file.c_str()); }
    } cleanup{hdd_path};
    ASSERT_TRUE(WriteSyntheticFat16HddImage(hdd_path));

    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(f.path));
    ASSERT_FALSE(db.IsFallbackInMemory());
    MachineRecord mach = KioskTxTestMachine("mach-p14-scan");
    mach.boot_mode = BootMode::REAL_HDD_BOOT;
    mach.primary_hdd_path = hdd_path;
    ASSERT_TRUE(db.InsertMachine(mach));
    // The second catalog insert rolls back the transaction it runs in
    ASSERT_TRUE(KioskTestRawExec(f.path,
        "CREATE TABLE p14_count (n INTEGER); INSERT INTO p14_count VALUES (0);"
        "CREATE TRIGGER p14_second BEFORE INSERT ON catalog_items BEGIN"
        " UPDATE p14_count SET n = n + 1;"
        " SELECT RAISE(ROLLBACK, 'second insert') WHERE (SELECT n FROM p14_count) >= 2; END;"));

    ImageCrawler::CrawlSummary summary;
    EXPECT_FALSE(ImageCrawler::ScanAndCatalogMachine(db, mach.id, "", summary));
    EXPECT_EQ(summary.total_discovered, 2);
    EXPECT_EQ(summary.newly_inserted, 0);
    EXPECT_EQ(summary.failed_inserts, 2);
    EXPECT_TRUE(db.GetItemsForMachine(mach.id).empty()) << "a partial scan was saved";

    // Without the trigger the same scan saves both
    ASSERT_TRUE(KioskTestRawExec(f.path, "DROP TRIGGER p14_second;"));
    ASSERT_TRUE(ImageCrawler::ScanAndCatalogMachine(db, mach.id, "", summary)) << summary.error_message;
    EXPECT_EQ(summary.newly_inserted, 2);
    EXPECT_EQ(db.GetItemsForMachine(mach.id).size(), 2u);
}

// An import whose publication fails leaves nothing behind: no item, no media rows, no new
// container machine, no deployed container folder
TEST(KioskDbTransactionTest, ImportPublishesItsRowsTogetherOrNotAtAll) {
    KioskTestDbFile f("p14_import");
    const std::string base_tmp = KioskHost::GetSessionDispatchImagePath() + ".p14_import";
    struct Cleanup {
        std::string zip, root;
        ~Cleanup() {
            KioskTestRemove(zip.c_str());
            kiosk_import::RemoveTreeRecursive(root);
        }
    } cleanup{base_tmp + ".zip", base_tmp + "_root"};

    std::vector<uint8_t> fake_exe(128, 0x90);
    fake_exe[0] = 'M'; fake_exe[1] = 'Z';
    std::vector<TestZipFileSpec> specs;
    specs.push_back({"TXG/TXG.EXE", fake_exe, true});
    specs.push_back({"TXG/goggame-14.info", StrToBytes("{\"name\":\"Transaction Game\",\"gameId\":\"14\"}"), false});
    specs.push_back({"TXG/DISC.GOG", BuildSyntheticIso9660Bytes("TXG_CD1"), false});
    ASSERT_TRUE(WriteSyntheticZipArchive(cleanup.zip, specs));

    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(f.path));
    ASSERT_FALSE(db.IsFallbackInMemory());
    const size_t machines_before = db.GetAllMachines().size();
    // The last step of publication, the disc's caddy binding, fails
    ASSERT_TRUE(KioskTestRawExec(f.path,
        "CREATE TRIGGER p14_binding BEFORE INSERT ON caddy_bindings"
        " BEGIN SELECT RAISE(ABORT, 'binding refused'); END;"));

    IngestOptions opts;
    opts.source_path = cleanup.zip;
    opts.deploy_mode = IngestDeployMode::APPLIANCE_CONTAINER;
    opts.kiosk_data_root = cleanup.root;
    IngestResult res = ArchiveImporter::ImportArchive(db, opts);
    EXPECT_FALSE(res.success);
    EXPECT_NE(res.error_message.find("caddy binding"), std::string::npos) << res.error_message;
    EXPECT_TRUE(db.GetAllCatalogItems().empty());
    EXPECT_TRUE(db.GetAllMedia().empty());
    EXPECT_EQ(db.GetAllMachines().size(), machines_before) << "the container machine was left behind";
    ASSERT_FALSE(res.deployed_path.empty());
    EXPECT_FALSE(kiosk_import::IsDirectory(res.deployed_path)) << "the container folder was left behind";

    // Once bindings can be written, the same import publishes all of it
    ASSERT_TRUE(KioskTestRawExec(f.path, "DROP TRIGGER p14_binding;"));
    res = ArchiveImporter::ImportArchive(db, opts);
    ASSERT_TRUE(res.success) << res.error_message;
    EXPECT_EQ(res.media_registered_count, 1);
    EXPECT_EQ(res.caddy_bindings_count, 1);
    EXPECT_EQ(db.GetAllMedia().size(), 1u);
    EXPECT_EQ(db.GetAllMachines().size(), machines_before + 1);
    EXPECT_EQ(db.GetCaddyBindingsForItem(res.catalog_item_id).size(), 1u);
}

// ----------------------------------------------------------------------------
// Mode B two-phase publication and streamed injection (Phase 9 part 15)
// ----------------------------------------------------------------------------
namespace {
// Everything up to the data area of WriteSyntheticFat16HddImage (MBR gap, VBR, both FATs and
// the root directory). File data goes straight into clusters that were free, and a rollback
// leaves them free and unreferenced, so only this metadata must come back byte for byte.
std::vector<uint8_t> P15ReadImage(const std::string& path) {
    std::vector<uint8_t> bytes;
    kiosk_import::ReadFileToBytes(path, bytes, 64U * 1024U * 1024U);
    const size_t metadata_bytes = (63U + 1U + 72U + 16U) * 512U;
    if (bytes.size() > metadata_bytes) bytes.resize(metadata_bytes);
    return bytes;
}

uint64_t P15FreeBytes(const std::string& path) {
    KioskFatVolume vol;
    return vol.OpenImageFile(path, /*writable=*/false) ? vol.ComputeFreeBytes() : 0;
}

struct P15ModeBFixture {
    KioskTestDbFile db_file;
    std::string base, hdd, zip, root;
    MachineRecord mach;
    explicit P15ModeBFixture(const char* tag)
        : db_file(tag),
          base(KioskHost::GetSessionDispatchImagePath() + ".p15_" + tag),
          hdd(base + "_hdd.img"), zip(base + ".zip"), root(base + "_root") {}
    ~P15ModeBFixture() {
        KioskTestRemove(zip.c_str());
        KioskTestRemove(hdd.c_str());
        KioskTestRemove(KioskFileSectorDevice::JournalPathFor(hdd).c_str());
        kiosk_import::RemoveTreeRecursive(root);
    }
    // Opens catalog.db, writes the guest image and registers its REAL_HDD_BOOT machine
    bool Setup(KioskDatabase& db) {
        if (!db.Open(db_file.path) || db.IsFallbackInMemory()) return false;
        if (!WriteSyntheticFat16HddImage(hdd)) return false;
        mach.id = "mach-p15";
        mach.display_name = "P15 Rig";
        mach.archetype_id = KioskArchetypes::DX2_486;
        mach.archetype_tier = 4;
        mach.boot_mode = BootMode::REAL_HDD_BOOT;
        mach.os_installed = true;
        mach.primary_hdd_path = hdd;
        if (!db.InsertMachine(mach)) return false;
        std::vector<uint8_t> fake_exe(128, 0x90);
        fake_exe[0] = 'M'; fake_exe[1] = 'Z';
        std::vector<TestZipFileSpec> specs;
        specs.push_back({"KQ6/SIERRA.EXE", fake_exe, true});
        specs.push_back({"KQ6/RESOURCE.CFG", StrToBytes("patchDir=C:\\\n"), false});
        return WriteSyntheticZipArchive(zip, specs);
    }
    IngestOptions Options() const {
        IngestOptions opts;
        opts.source_path = zip;
        opts.deploy_mode = IngestDeployMode::HDD_INJECT;
        opts.target_machine_id = mach.id;
        opts.kiosk_data_root = root;
        return opts;
    }
};
} // namespace

TEST(KioskModeBPublicationTest, PublishFailureLeavesTheGuestImageUntouched) {
    P15ModeBFixture fx("publish_fail");
    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(fx.Setup(db));
    const std::vector<uint8_t> before = P15ReadImage(fx.hdd);
    ASSERT_FALSE(before.empty());
    const uint64_t free_before = P15FreeBytes(fx.hdd);
    ASSERT_GT(free_before, 0u);

    ASSERT_TRUE(KioskTestRawExec(fx.db_file.path,
        "CREATE TRIGGER p15_item BEFORE INSERT ON catalog_items"
        " BEGIN SELECT RAISE(ABORT, 'item refused'); END;"));
    IngestResult res = ArchiveImporter::ImportArchive(db, fx.Options());
    EXPECT_FALSE(res.success);
    const std::string first_dir = res.deployed_path; // The folder the failed attempt chose
    ASSERT_EQ(first_dir.compare(0, 9, "C:\\GAMES\\"), 0) << first_dir;
    EXPECT_TRUE(db.GetAllCatalogItems().empty());
    EXPECT_FALSE(KioskFileSectorDevice::HasPendingJournal(fx.hdd));
    EXPECT_TRUE(P15ReadImage(fx.hdd) == before) << "the failed import changed the guest disk";
    EXPECT_EQ(P15FreeBytes(fx.hdd), free_before);
    {
        FatReadOnlyVfs vfs;
        ASSERT_TRUE(vfs.OpenImageFile(fx.hdd));
        FatDirEntry ent;
        EXPECT_FALSE(vfs.FindPath(first_dir, ent)) << "the injected folder was left behind";
    }

    // Once the catalog accepts the item, the same import gets the folder it would have had
    ASSERT_TRUE(KioskTestRawExec(fx.db_file.path, "DROP TRIGGER p15_item;"));
    res = ArchiveImporter::ImportArchive(db, fx.Options());
    ASSERT_TRUE(res.success) << res.error_message;
    EXPECT_EQ(res.deployed_path, first_dir);
    FatReadOnlyVfs vfs;
    ASSERT_TRUE(vfs.OpenImageFile(fx.hdd));
    FatDirEntry ent;
    EXPECT_TRUE(vfs.FindPath(res.deployed_path + "\\SIERRA.EXE", ent));
}

namespace {
// Clears the process-wide journal owner resolver and fault hooks however the test ends
struct P15ResolverGuard {
    FatFaultInjectionGuard faults;
    ~P15ResolverGuard() { KioskFileSectorDevice::SetJournalOwnerResolver(nullptr); }
};

void P15SetResolver(KioskJournalOwnerState answer, std::string* seen_tag = nullptr) {
    KioskFileSectorDevice::SetJournalOwnerResolver([answer, seen_tag](const std::string& tag) {
        if (seen_tag) *seen_tag = tag;
        return answer;
    });
}

// Stages C:\GAMES\P15\GAME.EXE and prepares the commit under owner tag "test:p15", then
// "loses power" before Finalize/Abort: the valid tagged journal is left behind.
void P15PrepareThenCrash(const std::string& hdd) {
    KioskFatVolume vol;
    std::string err;
    ASSERT_TRUE(vol.OpenImageFile(hdd, true, &err)) << err;
    uint32_t dir = 0;
    ASSERT_TRUE(vol.EnsureDirectoryPath("C:\\GAMES\\P15", false, dir, err)) << err;
    ASSERT_TRUE(vol.AddFile(dir, "GAME.EXE", std::vector<uint8_t>(1500, 0x4D), false, err)) << err;
    ASSERT_TRUE(vol.PrepareCommit("test:p15", &err)) << err;
    KioskFileSectorDevice::SetRollbackFaultInjection(0); // The abort below dies before any write
    EXPECT_FALSE(vol.AbortPreparedCommit());
}

bool P15HasGame(const std::string& hdd) {
    FatReadOnlyVfs vfs;
    FatDirEntry e;
    return vfs.OpenImageFile(hdd) && vfs.FindPath("C:\\GAMES\\P15\\GAME.EXE", e);
}
} // namespace

TEST(KioskModeBPublicationTest, PreparedCommitIsVisibleOnlyAfterFinalizeAndHoldsTheImage) {
    const std::string hdd = KioskHost::GetSessionDispatchImagePath() + ".p15_prep.img";
    const std::string journal = KioskFileSectorDevice::JournalPathFor(hdd);
    KioskTestRemove(journal.c_str());
    ASSERT_TRUE(WriteSyntheticFat16HddImage(hdd));
    P15ResolverGuard guard;
    {
        KioskFatVolume vol;
        std::string err;
        ASSERT_TRUE(vol.OpenImageFile(hdd, true, &err)) << err;
        uint32_t dir = 0;
        ASSERT_TRUE(vol.EnsureDirectoryPath("C:\\GAMES\\P15", false, dir, err)) << err;
        ASSERT_TRUE(vol.AddFile(dir, "GAME.EXE", std::vector<uint8_t>(1500, 0x4D), false, err)) << err;
        ASSERT_TRUE(vol.PrepareCommit("test:p15", &err)) << err;
        EXPECT_TRUE(vol.HasPreparedCommit());
        EXPECT_TRUE(TestFileExists(journal)) << "a prepared commit must stay undoable";
        // No other write while prepared
        EXPECT_FALSE(vol.IsWritable());
        EXPECT_FALSE(vol.AddFile(dir, "MORE.DAT", std::vector<uint8_t>(10, 1), false, err));
        // The launch path (another thread: this one owns the image lock) cannot recover, pin or
        // boot the image in between
        bool recovered = true, pinned = true;
        std::thread launcher([&]() {
            recovered = KioskFileSectorDevice::RecoverPendingJournal(hdd, nullptr, /*wait_for_lock=*/false);
            pinned = KioskFileSectorDevice::PinForGuestSession(hdd);
            if (pinned) KioskFileSectorDevice::ReleaseGuestSessionPin();
        });
        launcher.join();
        EXPECT_FALSE(recovered);
        EXPECT_FALSE(pinned);
        ASSERT_TRUE(vol.FinalizeCommit(&err)) << err;
        EXPECT_FALSE(TestFileExists(journal));
    }
    EXPECT_TRUE(P15HasGame(hdd));

    // Close() of a volume with a prepared commit rolls it back
    const std::vector<uint8_t> before = TestReadWholeFile(hdd);
    {
        KioskFatVolume vol;
        std::string err;
        ASSERT_TRUE(vol.OpenImageFile(hdd, true, &err)) << err;
        uint32_t dir = 0;
        ASSERT_TRUE(vol.EnsureDirectoryPath("C:\\GAMES\\P15B", false, dir, err)) << err;
        ASSERT_TRUE(vol.PrepareCommit("test:p15b", &err)) << err;
    }
    EXPECT_FALSE(TestFileExists(journal));
    const std::vector<uint8_t> after = TestReadWholeFile(hdd);
    ASSERT_EQ(before.size(), after.size());
    EXPECT_TRUE(std::equal(before.begin(), before.begin() + kSynthFat16RootOffset + kSynthFat16RootBytes, after.begin()));

    // AbandonPreparedCommit (owner outcome unknown) leaves the decision to recovery
    {
        KioskFatVolume vol;
        std::string err;
        ASSERT_TRUE(vol.OpenImageFile(hdd, true, &err)) << err;
        uint32_t dir = 0;
        ASSERT_TRUE(vol.EnsureDirectoryPath("C:\\GAMES\\P15C", false, dir, err)) << err;
        ASSERT_TRUE(vol.PrepareCommit("test:p15c", &err)) << err;
        vol.AbandonPreparedCommit();
        EXPECT_FALSE(vol.IsMounted());
    }
    EXPECT_TRUE(TestFileExists(journal));
    P15SetResolver(KioskJournalOwnerState::NOT_COMMITTED);
    ASSERT_TRUE(KioskFileSectorDevice::RecoverPendingJournal(hdd));
    EXPECT_FALSE(TestFileExists(journal));
    const std::vector<uint8_t> settled = TestReadWholeFile(hdd);
    EXPECT_TRUE(std::equal(before.begin(), before.begin() + kSynthFat16RootOffset + kSynthFat16RootBytes, settled.begin()));
    KioskTestRemove(hdd.c_str());
}

namespace {
// What another kiosk process holds: the image's cross-process lock, on a handle of its own
struct P15ForeignImageLock {
#if defined(_WIN32)
    HANDLE h = INVALID_HANDLE_VALUE;
    bool Lock(const std::string& image, bool exclusive) {
        h = CreateFileW(kiosk_import::Utf8ToWide(image + ".kiosk-lock").c_str(), GENERIC_READ | GENERIC_WRITE,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS,
                        FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) return false;
        OVERLAPPED ov;
        std::memset(&ov, 0, sizeof(ov));
        return LockFileEx(h, LOCKFILE_FAIL_IMMEDIATELY | (exclusive ? LOCKFILE_EXCLUSIVE_LOCK : 0), 0, 1, 0, &ov) != 0;
    }
    ~P15ForeignImageLock() { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); }
#else
    int fd = -1;
    bool Lock(const std::string& image, bool exclusive) {
        fd = open((image + ".kiosk-lock").c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
        return fd >= 0 && flock(fd, (exclusive ? LOCK_EX : LOCK_SH) | LOCK_NB) == 0;
    }
    ~P15ForeignImageLock() { if (fd >= 0) close(fd); }
#endif
};

// How DOSBox-X mounts a writable image (fopen_lock with lockmount): no sharing on Windows,
// flock(LOCK_EX) on POSIX. True if that mount would get the image writable.
bool P15DosboxCanMountWritable(const std::string& image) {
#if defined(_WIN32)
    HANDLE h = CreateFileW(kiosk_import::Utf8ToWide(image).c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    const bool locked = LockFile(h, 0, 0, 0xFFFFFFFF, 0xFFFFFFFF) != 0;
    if (locked) UnlockFile(h, 0, 0, 0xFFFFFFFF, 0xFFFFFFFF);
    CloseHandle(h);
    return locked;
#else
    const int fd = open(image.c_str(), O_RDWR | O_CLOEXEC);
    if (fd < 0) return false;
    const bool locked = flock(fd, LOCK_EX | LOCK_NB) == 0;
    close(fd);
    return locked;
#endif
}
} // namespace

TEST(KioskModeBPublicationTest, ImageLockSpansProcessesButNotTheGuestMount) {
    const std::string hdd = KioskHost::GetSessionDispatchImagePath() + ".p15_oslock.img";
    const std::string journal = KioskFileSectorDevice::JournalPathFor(hdd);
    KioskTestRemove(journal.c_str());
    ASSERT_TRUE(WriteSyntheticFat16HddImage(hdd));
    const std::string canonical_lock = KioskFileSectorDevice::JournalPathFor(hdd); // Same folder and spelling
    const std::string image = canonical_lock.substr(0, canonical_lock.size() - std::string(".kiosk-journal").size());
    struct Cleanup {
        std::string hdd, image;
        ~Cleanup() {
            KioskFileSectorDevice::ReleaseGuestSessionPin();
            KioskTestRemove(hdd.c_str());
            KioskHost::RemoveFile(image + ".kiosk-lock");
        }
    } cleanup{hdd, image};

    {
        // Another process writes (or recovers) the image: nothing here may touch or boot it
        P15ForeignImageLock writer;
        ASSERT_TRUE(writer.Lock(image, /*exclusive=*/true));
        EXPECT_FALSE(KioskFileSectorDevice::RecoverPendingJournal(hdd, nullptr, /*wait_for_lock=*/false));
        EXPECT_FALSE(KioskFileSectorDevice::PinForGuestSession(hdd));
        KioskFatVolume reader;
        EXPECT_FALSE(reader.OpenImageFile(hdd, /*writable=*/false));
    }
    {
        // Another process only reads it (or has it pinned for its guest): readers and pins share
        P15ForeignImageLock reader_elsewhere;
        ASSERT_TRUE(reader_elsewhere.Lock(image, /*exclusive=*/false));
        KioskFatVolume reader;
        EXPECT_TRUE(reader.OpenImageFile(hdd, /*writable=*/false));
        reader.Close();
        EXPECT_TRUE(KioskFileSectorDevice::PinForGuestSession(hdd));
        KioskFileSectorDevice::ReleaseGuestSessionPin();
    }
    // This process pins the image for its guest: other processes cannot write it, but DOSBox-X's
    // own exclusive mount (lockmount) must still get it writable
    ASSERT_TRUE(KioskFileSectorDevice::PinForGuestSession(hdd));
    {
        P15ForeignImageLock writer;
        EXPECT_FALSE(writer.Lock(image, /*exclusive=*/true));
    }
    EXPECT_TRUE(P15DosboxCanMountWritable(hdd)) << "the pin must not hold the image file itself";
    KioskFileSectorDevice::ReleaseGuestSessionPin();
    {
        P15ForeignImageLock writer;
        EXPECT_TRUE(writer.Lock(image, /*exclusive=*/true));
    }
    // A writer here holds it across processes until it closes
    {
        KioskFatVolume vol;
        ASSERT_TRUE(vol.OpenImageFile(hdd, /*writable=*/true));
        P15ForeignImageLock other;
        EXPECT_FALSE(other.Lock(image, /*exclusive=*/false));
    }
    // A sidecar that exists but cannot be opened is busy, never silently unlocked
#if defined(_WIN32)
    {
        HANDLE unshared = CreateFileW(kiosk_import::Utf8ToWide(image + ".kiosk-lock").c_str(),
                                      GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        ASSERT_NE(unshared, INVALID_HANDLE_VALUE);
        EXPECT_FALSE(KioskFileSectorDevice::PinForGuestSession(hdd));
        EXPECT_FALSE(KioskFileSectorDevice::RecoverPendingJournal(hdd, nullptr, /*wait_for_lock=*/false));
        CloseHandle(unshared);
    }
#else
    if (geteuid() != 0) { // root ignores file modes
        ASSERT_EQ(chmod((image + ".kiosk-lock").c_str(), 0), 0);
        EXPECT_FALSE(KioskFileSectorDevice::PinForGuestSession(hdd));
        ASSERT_EQ(chmod((image + ".kiosk-lock").c_str(), 0644), 0);
    }
#endif
    EXPECT_TRUE(KioskFileSectorDevice::PinForGuestSession(hdd));
    KioskFileSectorDevice::ReleaseGuestSessionPin();
}

TEST(KioskModeBPublicationTest, MemoryDeviceTwoPhaseCommitAppliesAtFinalize) {
    const std::string hdd = KioskHost::GetSessionDispatchImagePath() + ".p15_mem.img";
    ASSERT_TRUE(WriteSyntheticFat16HddImage(hdd));
    std::vector<uint8_t> image = TestReadWholeFile(hdd);
    KioskTestRemove(hdd.c_str());
    const std::vector<uint8_t> original = image;
    KioskMemorySectorDevice dev(image, KioskMemorySectorDevice::kWritable);
    KioskFatVolume vol;
    std::string err;
    ASSERT_TRUE(vol.Mount(&dev, &err)) << err;
    uint32_t dir = 0;
    ASSERT_TRUE(vol.EnsureDirectoryPath("C:\\MEM", false, dir, err)) << err;
    // Not durable, so no owner tag: recovery could never settle it
    EXPECT_FALSE(vol.PrepareCommit("test:mem", &err));
    EXPECT_FALSE(vol.IsMounted());

    ASSERT_TRUE(vol.Mount(&dev, &err)) << err;
    ASSERT_TRUE(vol.EnsureDirectoryPath("C:\\MEM", false, dir, err)) << err;
    ASSERT_TRUE(vol.PrepareCommit("", &err)) << err;
    EXPECT_TRUE(std::equal(original.begin(), original.begin() + kSynthFat16RootOffset + kSynthFat16RootBytes,
                           image.begin())) << "the default device applies nothing before Finalize";
    ASSERT_TRUE(vol.FinalizeCommit(&err)) << err;
    EXPECT_TRUE(vol.PathExists("C:\\MEM"));
}

TEST(KioskModeBPublicationTest, CrashBetweenPhasesIsSettledByTheOwnerResolver) {
    const std::string hdd = KioskHost::GetSessionDispatchImagePath() + ".p15_crash.img";
    const std::string journal = KioskFileSectorDevice::JournalPathFor(hdd);
    KioskTestRemove(journal.c_str());
    ASSERT_TRUE(WriteSyntheticFat16HddImage(hdd));
    const std::vector<uint8_t> original = TestReadWholeFile(hdd);
    P15ResolverGuard guard;

    // Owner did not commit: roll back to the original metadata
    P15PrepareThenCrash(hdd);
    ASSERT_TRUE(TestFileExists(journal));
    std::string seen;
    P15SetResolver(KioskJournalOwnerState::NOT_COMMITTED, &seen);
    bool rolled_back = false;
    ASSERT_TRUE(KioskFileSectorDevice::RecoverPendingJournal(hdd, &rolled_back));
    EXPECT_EQ(seen, "test:p15");
    EXPECT_TRUE(rolled_back);
    EXPECT_FALSE(TestFileExists(journal));
    const std::vector<uint8_t> recovered = TestReadWholeFile(hdd);
    EXPECT_TRUE(std::equal(original.begin(), original.begin() + kSynthFat16RootOffset + kSynthFat16RootBytes,
                           recovered.begin()));
    EXPECT_FALSE(P15HasGame(hdd));

    // Owner committed: keep the new contents (roll forward)
    P15PrepareThenCrash(hdd);
    ASSERT_TRUE(TestFileExists(journal));
    P15SetResolver(KioskJournalOwnerState::COMMITTED);
#if defined(_WIN32)
    {
        // A journal that cannot be removed (held open without delete sharing) is not settled
        KioskTestIfstream holder(journal.c_str(), std::ios::binary);
        ASSERT_TRUE(holder.is_open());
        EXPECT_FALSE(KioskFileSectorDevice::RecoverPendingJournal(hdd));
        EXPECT_TRUE(TestFileExists(journal));
    }
#endif
    rolled_back = true;
    ASSERT_TRUE(KioskFileSectorDevice::RecoverPendingJournal(hdd, &rolled_back));
    EXPECT_FALSE(rolled_back);
    EXPECT_FALSE(TestFileExists(journal));
    EXPECT_TRUE(P15HasGame(hdd));

    // Owner committed, but the image no longer holds what was committed (changed outside the
    // kiosk): the journal is set aside, never silently accepted
    KioskTestRemove((journal + ".bad").c_str());
    ASSERT_TRUE(WriteSyntheticFat16HddImage(hdd)); // Fresh image: GAME.EXE is already on this one
    P15PrepareThenCrash(hdd);
    ASSERT_TRUE(TestFileExists(journal));
    {
        const std::vector<uint8_t> j = TestReadWholeFile(journal);
        const size_t header = 32U + 2U + (j[32] | (j[33] << 8));
        uint64_t lba = 0;
        for (int b = 7; b >= 0; --b) lba = (lba << 8) | j[header + static_cast<size_t>(b)];
        // Put the sector's original contents back, as an outside writer might
        KioskTestFstream img(hdd.c_str(), std::ios::binary | std::ios::in | std::ios::out);
        ASSERT_TRUE(img.is_open());
        img.seekp(static_cast<std::streamoff>(lba * 512U));
        img.write(reinterpret_cast<const char*>(j.data() + header + 8U), 512);
    }
    ASSERT_TRUE(KioskFileSectorDevice::RecoverPendingJournal(hdd));
    EXPECT_FALSE(TestFileExists(journal));
    EXPECT_TRUE(TestFileExists(journal + ".bad"));
    KioskTestRemove((journal + ".bad").c_str());
    KioskTestRemove(hdd.c_str());
}

TEST(KioskModeBPublicationTest, JournalRemovalCountsOnlyOnceItIsDurable) {
    const std::string hdd = KioskHost::GetSessionDispatchImagePath() + ".p15_dirsync.img";
    const std::string journal = KioskFileSectorDevice::JournalPathFor(hdd);
    KioskTestRemove(journal.c_str());
    ASSERT_TRUE(WriteSyntheticFat16HddImage(hdd));
    P15ResolverGuard guard;
    struct DirSyncGuard {
        ~DirSyncGuard() { KioskSetDirectorySyncFaultInjection(false); }
    } dir_sync_guard;

    P15PrepareThenCrash(hdd);
    ASSERT_TRUE(TestFileExists(journal));
    P15SetResolver(KioskJournalOwnerState::NOT_COMMITTED);
    // The rollback lands and the journal is removed, but the folder sync fails: a power cut
    // could bring the journal back, so the recovery is not reported as done
    KioskSetDirectorySyncFaultInjection(true);
    EXPECT_FALSE(KioskFileSectorDevice::RecoverPendingJournal(hdd));
    EXPECT_FALSE(TestFileExists(journal));
    EXPECT_FALSE(P15HasGame(hdd));
    // The next attempt finds the journal gone and retries the sync: still failing, not settled
    KioskSetDirectorySyncFaultInjection(true);
    EXPECT_FALSE(KioskFileSectorDevice::RecoverPendingJournal(hdd));
    // Once the sync lands it is settled
    EXPECT_TRUE(KioskFileSectorDevice::RecoverPendingJournal(hdd));
    EXPECT_TRUE(KioskFileSectorDevice::RecoverPendingJournal(hdd));

    // The same holds for an abort in this process: its rollback lands, but a removal whose
    // folder sync failed is reported, and settled by the next recovery
    {
        KioskFatVolume vol;
        std::string err;
        ASSERT_TRUE(vol.OpenImageFile(hdd, true, &err)) << err;
        uint32_t dir = 0;
        ASSERT_TRUE(vol.EnsureDirectoryPath("C:\\GAMES\\P15D", false, dir, err)) << err;
        ASSERT_TRUE(vol.PrepareCommit("test:p15d", &err)) << err;
        KioskSetDirectorySyncFaultInjection(true);
        EXPECT_FALSE(vol.AbortPreparedCommit());
    }
    EXPECT_FALSE(TestFileExists(journal));
    KioskSetDirectorySyncFaultInjection(true);
    EXPECT_FALSE(KioskFileSectorDevice::RecoverPendingJournal(hdd));
    EXPECT_TRUE(KioskFileSectorDevice::RecoverPendingJournal(hdd));
    KioskTestRemove(hdd.c_str());
}

TEST(KioskModeBPublicationTest, UnknownOwnerKeepsTheJournalAndTheImageOutOfUse) {
    const std::string hdd = KioskHost::GetSessionDispatchImagePath() + ".p15_unknown.img";
    const std::string journal = KioskFileSectorDevice::JournalPathFor(hdd);
    KioskTestRemove(journal.c_str());
    ASSERT_TRUE(WriteSyntheticFat16HddImage(hdd));
    P15ResolverGuard guard;

    P15PrepareThenCrash(hdd);
    ASSERT_TRUE(TestFileExists(journal));
    // No resolver, then one that cannot tell: never guess, never boot
    for (int pass = 0; pass < 2; ++pass) {
        if (pass == 1) P15SetResolver(KioskJournalOwnerState::UNKNOWN);
        EXPECT_FALSE(KioskFileSectorDevice::RecoverPendingJournal(hdd));
        EXPECT_TRUE(TestFileExists(journal));
        EXPECT_FALSE(KioskFileSectorDevice::PinForGuestSession(hdd));
        KioskFatVolume vol;
        EXPECT_FALSE(vol.OpenImageFile(hdd, true));
    }
    // Once the owner can answer, the image is usable again
    P15SetResolver(KioskJournalOwnerState::COMMITTED);
    ASSERT_TRUE(KioskFileSectorDevice::RecoverPendingJournal(hdd));
    EXPECT_TRUE(P15HasGame(hdd));
    ASSERT_TRUE(KioskFileSectorDevice::PinForGuestSession(hdd));
    KioskFileSectorDevice::ReleaseGuestSessionPin();
    KioskTestRemove(hdd.c_str());
}

TEST(KioskModeBPublicationTest, UntaggedV4JournalFromTheLastBuildStillRollsBack) {
    const std::string hdd = KioskHost::GetSessionDispatchImagePath() + ".p15_v4.img";
    const std::string journal = KioskFileSectorDevice::JournalPathFor(hdd);
    KioskTestRemove(journal.c_str());
    ASSERT_TRUE(WriteSyntheticFat16HddImage(hdd));
    const std::vector<uint8_t> original = TestReadWholeFile(hdd);
    FatFaultInjectionGuard guard;

    // A power cut mid-commit leaves an untagged v5 journal; rewrite it as the v4 layout
    KioskFileSectorDevice::SetCommitFaultInjection(2);
    EXPECT_FALSE(BootInjector::GetInstance().EnsureOneTimeAutoexecHook(hdd));
    std::vector<uint8_t> j = TestReadWholeFile(journal);
    ASSERT_GT(j.size(), 34u + 12u);
    ASSERT_EQ(0, std::memcmp(j.data(), "KSKJRNL5", 8));
    ASSERT_EQ(0, j[32]); // tag_len == 0
    ASSERT_EQ(0, j[33]);
    j.erase(j.begin() + 32, j.begin() + 34);
    j.resize(j.size() - 12); // Old CRC + end magic
    std::memcpy(j.data(), "KSKJRNL4", 8);
    const uint32_t crc = static_cast<uint32_t>(crc32(0L, j.data(), static_cast<uInt>(j.size())));
    for (int b = 0; b < 4; ++b) j.push_back(static_cast<uint8_t>((crc >> (8 * b)) & 0xFFU));
    const char end4[8] = {'K', 'S', 'K', 'J', 'E', 'N', 'D', '4'};
    j.insert(j.end(), end4, end4 + 8);
    {
        KioskTestOfstream out(journal.c_str(), std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(j.data()), static_cast<std::streamsize>(j.size()));
    }

    bool rolled_back = false;
    ASSERT_TRUE(KioskFileSectorDevice::RecoverPendingJournal(hdd, &rolled_back));
    EXPECT_TRUE(rolled_back);
    EXPECT_FALSE(TestFileExists(journal));
    EXPECT_FALSE(TestFileExists(journal + ".bad")) << "a v4 journal is still a valid undo log";
    const std::vector<uint8_t> recovered = TestReadWholeFile(hdd);
    EXPECT_TRUE(std::equal(original.begin(), original.begin() + kSynthFat16RootOffset + kSynthFat16RootBytes,
                           recovered.begin()));
    KioskTestRemove(hdd.c_str());
}

TEST(KioskModeBPublicationTest, CatalogResolverAnswersFromCatalogDbOnly) {
    KioskTestDbFile f("p15_resolver");
    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(db.Open(f.path));
    ASSERT_FALSE(db.IsFallbackInMemory());
    MachineRecord m;
    m.id = "mach-p15-res";
    m.display_name = "Res";
    m.archetype_id = KioskArchetypes::DX2_486;
    m.boot_mode = BootMode::REAL_HDD_BOOT;
    ASSERT_TRUE(db.InsertMachine(m));
    CatalogItemRecord item;
    item.id = "item-p15-res";
    item.title = "Resolver";
    item.machine_id = m.id;
    item.item_type = "GAME";
    item.source_origin = "MANUAL";
    item.guest_working_dir = "C:\\RES";
    item.guest_executable = "RES.EXE";
    ASSERT_TRUE(db.InsertCatalogItem(item));

    // Each catalog has its own random id, kept across reopening (schema v2, kiosk_meta)
    const std::string catalog_id = db.GetCatalogId();
    ASSERT_EQ(catalog_id.size(), 32u);
    db.Close();
    ASSERT_TRUE(db.Open(f.path));
    EXPECT_EQ(db.GetCatalogId(), catalog_id);
    {
        KioskTestDbFile other("p15_resolver_other");
        KioskDatabase& db2 = KioskDatabase::GetInstance();
        db2.Close();
        ASSERT_TRUE(db2.Open(other.path));
        EXPECT_NE(db2.GetCatalogId(), catalog_id);
        db2.Close();
    }
    ASSERT_TRUE(db.Open(f.path));

    const std::string tag = KioskCatalogJournalOwnerTag("item-p15-res", catalog_id);
    const std::string later = KioskCatalogJournalOwnerTag("item-p15-later", catalog_id);
    EXPECT_EQ(tag, "catalog_item:item-p15-res|catalog:" + catalog_id);
    EXPECT_EQ(KioskCatalogJournalOwnerState(db, "other:item-p15-res"), KioskJournalOwnerState::UNKNOWN);
    EXPECT_EQ(KioskCatalogJournalOwnerState(db, "catalog_item:"), KioskJournalOwnerState::UNKNOWN);
    EXPECT_EQ(KioskCatalogJournalOwnerState(db, "catalog_item:item-p15-res"), KioskJournalOwnerState::UNKNOWN);

    // The receipt decides. None yet: this catalog never started that import (or is older than it)
    EXPECT_EQ(KioskCatalogJournalOwnerState(db, tag), KioskJournalOwnerState::UNKNOWN);
    ASSERT_TRUE(db.RecordPublicationIntent(tag));
    EXPECT_FALSE(db.RecordPublicationIntent(tag)) << "one receipt per journal tag";
    EXPECT_EQ(KioskCatalogJournalOwnerState(db, tag), KioskJournalOwnerState::NOT_COMMITTED);
    // Uncommitted rows are not an answer (e.g. a ROLLBACK that failed left a transaction open)
    {
        KioskDatabase::Transaction tx(db);
        ASSERT_TRUE(tx.IsActive());
        ASSERT_TRUE(db.MarkPublicationPublished(tag));
        EXPECT_EQ(KioskCatalogJournalOwnerState(db, tag), KioskJournalOwnerState::UNKNOWN);
    }
    EXPECT_EQ(KioskCatalogJournalOwnerState(db, tag), KioskJournalOwnerState::NOT_COMMITTED); // Rolled back
    {
        KioskDatabase::Transaction tx(db);
        ASSERT_TRUE(db.MarkPublicationPublished(tag));
        ASSERT_TRUE(tx.Commit());
    }
    EXPECT_EQ(KioskCatalogJournalOwnerState(db, tag), KioskJournalOwnerState::COMMITTED);
    EXPECT_FALSE(db.MarkPublicationPublished(tag)) << "only a pending receipt is published";
    // The receipt outlives the item and its machine: the import did commit, so its files stay
    ASSERT_TRUE(db.DeleteCatalogItem(item.id));
    EXPECT_EQ(KioskCatalogJournalOwnerState(db, tag), KioskJournalOwnerState::COMMITTED);
    ASSERT_TRUE(db.DeleteMachine(m.id));
    EXPECT_EQ(KioskCatalogJournalOwnerState(db, tag), KioskJournalOwnerState::COMMITTED);
    // Another catalog (another -kiosk-db, a new empty catalog.db) never had the import
    EXPECT_EQ(KioskCatalogJournalOwnerState(db, KioskCatalogJournalOwnerTag("item-p15-res",
                                                                            "0123456789abcdef0123456789abcdef")),
              KioskJournalOwnerState::UNKNOWN);

    // A backup of this catalog taken before a later import has the same catalog id but no
    // receipt for it: it must not settle (roll back) that import's journal
    const std::string backup = f.path + ".backup.db";
    db.Close(); // Checkpoints the WAL into the file
    ASSERT_TRUE(kiosk_import::CopyFileStream(f.path, backup));
    struct BackupCleanup {
        std::string path;
        ~BackupCleanup() {
            const char* suffixes[] = {"", "-wal", "-shm", "-journal", ".bak"};
            for (const char* s : suffixes) KioskTestRemove((path + s).c_str());
        }
    } backup_cleanup{backup};
    ASSERT_TRUE(db.Open(f.path));
    ASSERT_TRUE(db.RecordPublicationIntent(later));
    {
        KioskDatabase::Transaction tx(db);
        ASSERT_TRUE(db.MarkPublicationPublished(later));
        ASSERT_TRUE(tx.Commit());
    }
    EXPECT_EQ(KioskCatalogJournalOwnerState(db, later), KioskJournalOwnerState::COMMITTED);
    db.Close();
    ASSERT_TRUE(db.Open(backup));
    EXPECT_EQ(db.GetCatalogId(), catalog_id);
    EXPECT_EQ(KioskCatalogJournalOwnerState(db, later), KioskJournalOwnerState::UNKNOWN);
    EXPECT_EQ(KioskCatalogJournalOwnerState(db, tag), KioskJournalOwnerState::COMMITTED); // Older import: known
    db.Close();
    ASSERT_TRUE(db.Open(f.path));
    const std::string absent = KioskCatalogJournalOwnerTag("item-never-recorded", catalog_id);
    EXPECT_EQ(KioskCatalogJournalOwnerState(db, absent), KioskJournalOwnerState::UNKNOWN);
    // A receipt is recorded only outside a transaction (it must be durable before the disk
    // commit is prepared)
    {
        KioskDatabase::Transaction tx(db);
        EXPECT_FALSE(db.RecordPublicationIntent(absent));
    }

    // A temporary in-memory catalog cannot know what catalog.db holds
    ASSERT_TRUE(db.Open("/invalid_nonexistent_root_dir_9999/catalog.db"));
    ASSERT_TRUE(db.IsFallbackInMemory());
    EXPECT_EQ(KioskCatalogJournalOwnerState(db, absent), KioskJournalOwnerState::UNKNOWN);
    db.Close();
    EXPECT_EQ(KioskCatalogJournalOwnerState(db, tag), KioskJournalOwnerState::UNKNOWN);
}

TEST(KioskModeBPublicationTest, FailedCommitPointAfterPublishIsRolledForward) {
    P15ModeBFixture fx("finalize_fault");
    KioskDatabase& db = KioskDatabase::GetInstance();
    ASSERT_TRUE(fx.Setup(db));
    P15ResolverGuard guard;

    // The FAT commit point fails after the catalog committed: the import is published
    KioskFileSectorDevice::SetCommitInvalidateFault(true);
    IngestResult res = ArchiveImporter::ImportArchive(db, fx.Options());
    ASSERT_TRUE(res.success) << res.error_message;
    CatalogItemRecord published;
    ASSERT_TRUE(db.GetItem(res.catalog_item_id, published));
    ASSERT_TRUE(KioskFileSectorDevice::HasPendingJournal(fx.hdd));
    EXPECT_FALSE(KioskFileSectorDevice::RecoverPendingJournal(fx.hdd)) << "no resolver: must not guess";

    // With the catalog resolver (as KioskManager registers it) recovery keeps the files
    KioskFileSectorDevice::SetJournalOwnerResolver([&db](const std::string& tag) {
        return KioskCatalogJournalOwnerState(db, tag);
    });
    bool rolled_back = true;
    ASSERT_TRUE(KioskFileSectorDevice::RecoverPendingJournal(fx.hdd, &rolled_back));
    EXPECT_FALSE(rolled_back);
    FatReadOnlyVfs vfs;
    ASSERT_TRUE(vfs.OpenImageFile(fx.hdd));
    FatDirEntry ent;
    EXPECT_TRUE(vfs.FindPath(res.deployed_path + "\\SIERRA.EXE", ent));
    EXPECT_EQ(published.guest_working_dir.compare(0, res.deployed_path.size(), res.deployed_path), 0);
}

namespace {
// Writes `size` bytes of zeros (by extending the file) with the given bytes patched in
bool P15WriteSparseFile(const std::string& path, uint64_t size,
                        const std::vector<std::pair<uint64_t, uint8_t>>& marks) {
    std::FILE* f = KioskHost::OpenFile(path, "wb");
    if (!f) return false;
    bool ok = true;
    std::vector<std::pair<uint64_t, uint8_t>> all(marks);
    if (size > 0) all.push_back(std::make_pair(size - 1U, static_cast<uint8_t>(0)));
    for (size_t i = 0; i < all.size() && ok; ++i) {
#if defined(_WIN32)
        ok = _fseeki64(f, static_cast<__int64>(all[i].first), SEEK_SET) == 0;
#else
        ok = fseeko(f, static_cast<off_t>(all[i].first), SEEK_SET) == 0;
#endif
        ok = ok && std::fputc(all[i].second, f) != EOF;
    }
    // The trailing zero was written last, so marks at size - 1 are rewritten here
    for (size_t i = 0; i < marks.size() && ok; ++i) {
        if (marks[i].first != size - 1U) continue;
#if defined(_WIN32)
        ok = _fseeki64(f, static_cast<__int64>(marks[i].first), SEEK_SET) == 0;
#else
        ok = fseeko(f, static_cast<off_t>(marks[i].first), SEEK_SET) == 0;
#endif
        ok = ok && std::fputc(marks[i].second, f) != EOF;
    }
    return std::fclose(f) == 0 && ok;
}

// An empty FAT16 partition with 16 sectors (8 KB) per cluster: room for files over 256 MB
bool P15WriteLargeFat16Image(const std::string& path, uint32_t part_secs) {
    const uint32_t part_lba = 63;
    const uint32_t spc = 16, reserved = 1, root_secs = 32;
    const uint32_t clusters_est = (part_secs - reserved - root_secs) / spc;
    const uint32_t fat_secs = ((clusters_est + 2U) * 2U + 511U) / 512U;
    std::vector<uint8_t> head(static_cast<size_t>(part_lba + reserved + 2U * fat_secs + root_secs) * 512U, 0);
    head[510] = 0x55; head[511] = 0xAA;
    uint8_t* p0 = head.data() + 0x1BE;
    p0[0] = 0x80; p0[4] = 0x06;
    TestWriteLe32(p0 + 8, part_lba);
    TestWriteLe32(p0 + 12, part_secs);
    uint8_t* vbr = head.data() + static_cast<size_t>(part_lba) * 512U;
    vbr[0] = 0xEB; vbr[1] = 0x3C; vbr[2] = 0x90;
    TestWriteLe16(vbr + 11, 512);
    vbr[13] = static_cast<uint8_t>(spc);
    TestWriteLe16(vbr + 14, static_cast<uint16_t>(reserved));
    vbr[16] = 2;
    TestWriteLe16(vbr + 17, static_cast<uint16_t>(root_secs * 16U));
    TestWriteLe16(vbr + 19, 0);
    vbr[21] = 0xF8;
    TestWriteLe16(vbr + 22, static_cast<uint16_t>(fat_secs));
    TestWriteLe32(vbr + 32, part_secs);
    vbr[510] = 0x55; vbr[511] = 0xAA;
    for (uint32_t fat = 0; fat < 2; ++fat) {
        uint8_t* f = head.data() + static_cast<size_t>(part_lba + reserved + fat * fat_secs) * 512U;
        TestWriteLe16(f, 0xFFF8);
        TestWriteLe16(f + 2, 0xFFFF);
    }
    if (!kiosk_import::WriteBytesToFile(path, head.data(), head.size())) return false;
    std::FILE* f = KioskHost::OpenFile(path, "rb+");
    if (!f) return false;
    const uint64_t total = static_cast<uint64_t>(part_lba + part_secs) * 512U;
#if defined(_WIN32)
    bool ok = _fseeki64(f, static_cast<__int64>(total - 1U), SEEK_SET) == 0;
#else
    bool ok = fseeko(f, static_cast<off_t>(total - 1U), SEEK_SET) == 0;
#endif
    ok = ok && std::fputc(0, f) != EOF;
    return std::fclose(f) == 0 && ok;
}
} // namespace

TEST(KioskModeBPublicationTest, AddFileFromHostStreamsExactContents) {
    const std::string base = KioskHost::GetSessionDispatchImagePath() + ".p15_stream";
    const std::string hdd = base + ".img";
    const std::string dir = base + "_src_J\xC3\xB6ns"; // UTF-8 host path
    struct Cleanup {
        std::string hdd, dir;
        ~Cleanup() {
            KioskTestRemove(hdd.c_str());
            KioskTestRemove(KioskFileSectorDevice::JournalPathFor(hdd).c_str());
            kiosk_import::RemoveTreeRecursive(dir);
        }
    } cleanup{hdd, dir};
    ASSERT_TRUE(WriteSyntheticFat16HddImage(hdd)); // 1 sector per cluster
    ASSERT_TRUE(kiosk_import::MakeDirRecursive(dir));

    std::vector<uint8_t> data(512U * 7U + 123U);
    for (size_t i = 0; i < data.size(); ++i) data[i] = static_cast<uint8_t>((i * 31U + 7U) & 0xFFU);
    const std::string odd = kiosk_import::JoinPath(dir, "ODD.DAT");
    const std::string empty = kiosk_import::JoinPath(dir, "EMPTY.DAT");
    ASSERT_TRUE(kiosk_import::WriteBytesToFile(odd, data.data(), data.size()));
    ASSERT_TRUE(kiosk_import::WriteBytesToFile(empty, nullptr, 0));

    const uint64_t free_before = P15FreeBytes(hdd);
    {
        KioskFatVolume vol;
        std::string err;
        ASSERT_TRUE(vol.OpenImageFile(hdd, true, &err)) << err;
        uint32_t d = 0;
        ASSERT_TRUE(vol.EnsureDirectoryPath("C:\\STREAM", false, d, err)) << err;
        ASSERT_TRUE(vol.AddFileFromHost(d, "ODD.DAT", odd, false, err)) << err;
        ASSERT_TRUE(vol.AddFileFromHost(d, "EMPTY.DAT", empty, false, err)) << err;
        EXPECT_FALSE(vol.AddFileFromHost(d, "GONE.DAT", kiosk_import::JoinPath(dir, "GONE.DAT"), false, err));
        EXPECT_FALSE(err.empty());
        EXPECT_FALSE(vol.AddFileFromHost(d, "ODD.DAT", odd, false, err)) << "an existing name is refused";
        ASSERT_TRUE(vol.Commit(&err)) << err;
    }
    FatReadOnlyVfs vfs;
    ASSERT_TRUE(vfs.OpenImageFile(hdd));
    FatDirEntry e;
    ASSERT_TRUE(vfs.FindPath("C:\\STREAM\\ODD.DAT", e));
    EXPECT_EQ(e.file_size, data.size());
    std::vector<uint8_t> back;
    ASSERT_TRUE(vfs.ReadFile(e, back));
    EXPECT_TRUE(back == data);
    ASSERT_TRUE(vfs.FindPath("C:\\STREAM\\EMPTY.DAT", e));
    EXPECT_EQ(e.file_size, 0u);
    EXPECT_EQ(e.first_cluster, 0u);
    EXPECT_FALSE(vfs.FindPath("C:\\STREAM\\GONE.DAT", e));
    vfs.Close();
    // The directory cluster and 8 data clusters; the refused files took nothing
    EXPECT_EQ(free_before - P15FreeBytes(hdd), 9U * 512U);
}

TEST(KioskModeBPublicationTest, InjectionStreamsFilesLargerThan256MB) {
    const std::string base = KioskHost::GetSessionDispatchImagePath() + ".p15_big";
    const std::string hdd = base + ".img";
    const std::string dir = base + "_src";
    struct Cleanup {
        std::string hdd, dir;
        ~Cleanup() {
            KioskTestRemove(hdd.c_str());
            KioskTestRemove(KioskFileSectorDevice::JournalPathFor(hdd).c_str());
            kiosk_import::RemoveTreeRecursive(dir);
        }
    } cleanup{hdd, dir};
    ASSERT_TRUE(P15WriteLargeFat16Image(hdd, 640000U)); // ~327 MB of 8 KB clusters
    ASSERT_TRUE(kiosk_import::MakeDirRecursive(kiosk_import::JoinPath(dir, "DATA")));
    const uint64_t big_size = 256ULL * 1024ULL * 1024ULL + 3007ULL; // Over the old whole-file cap
    std::vector<std::pair<uint64_t, uint8_t>> marks;
    marks.push_back(std::make_pair(0ULL, static_cast<uint8_t>('B')));
    marks.push_back(std::make_pair(8191ULL, static_cast<uint8_t>(0x11)));        // Last byte of cluster 1
    marks.push_back(std::make_pair(8192ULL, static_cast<uint8_t>(0x22)));        // First byte of cluster 2
    marks.push_back(std::make_pair(200000000ULL, static_cast<uint8_t>(0x33)));
    marks.push_back(std::make_pair(big_size - 1ULL, static_cast<uint8_t>(0x44)));
    ASSERT_TRUE(P15WriteSparseFile(kiosk_import::JoinPath(kiosk_import::JoinPath(dir, "DATA"), "BIG.DAT"), big_size, marks));
    const std::vector<uint8_t> exe(64, 0x90);
    ASSERT_TRUE(kiosk_import::WriteBytesToFile(kiosk_import::JoinPath(dir, "GAME.EXE"), exe.data(), exe.size()));

    {
        KioskFatVolume vol;
        std::string err;
        ASSERT_TRUE(vol.OpenImageFile(hdd, true, &err)) << err;
        ASSERT_TRUE(ArchiveImporter::StageDirectoryIntoFatVolume(vol, dir, "C:\\GAMES\\BIG", false, err)) << err;
        ASSERT_TRUE(vol.Commit(&err)) << err;
    }
    FatReadOnlyVfs vfs;
    ASSERT_TRUE(vfs.OpenImageFile(hdd));
    FatDirEntry e;
    ASSERT_TRUE(vfs.FindPath("C:\\GAMES\\BIG\\GAME.EXE", e));
    ASSERT_TRUE(vfs.FindPath("C:\\GAMES\\BIG\\DATA\\BIG.DAT", e));
    EXPECT_EQ(e.file_size, big_size);
    std::vector<uint8_t> back;
    ASSERT_TRUE(vfs.ReadFile(e, back, static_cast<size_t>(big_size)));
    ASSERT_EQ(back.size(), big_size);
    for (size_t i = 0; i < marks.size(); ++i) {
        EXPECT_EQ(back[static_cast<size_t>(marks[i].first)], marks[i].second) << "offset " << marks[i].first;
    }
    EXPECT_EQ(back[100], 0);
    EXPECT_EQ(back[static_cast<size_t>(big_size - 2ULL)], 0);
}

// ----------------------------------------------------------------------------
// Kiosk behaviour in upstream files is gated on -kiosk-mode (Phase 9 part 16)
// ----------------------------------------------------------------------------
TEST(KioskUpstreamGateTest, ModeSlotFollowsKioskManager) {
    KioskTestModeGuard restore(false);
    KioskManager& mgr = KioskManager::GetInstance();
    const bool was_active = mgr.IsKioskModeActive();
    mgr.SetKioskModeActive(true);
    EXPECT_TRUE(Kiosk_IsModeActive());
    mgr.SetKioskModeActive(false);
    EXPECT_FALSE(Kiosk_IsModeActive());
    mgr.SetKioskModeActive(was_active);
}

TEST(KioskUpstreamGateTest, LockProgramIsNotAddedToZOutsideKioskMode) {
    // A kiosk build run without -kiosk-mode keeps upstream's Z: (found by the §9.4 harness:
    // Z:\SYSTEM\KIOSKLCK.COM was listed in every session). In kiosk mode it is registered at
    // DOS init, after -kiosk-mode has set the mode; registering it again here would add a
    // duplicate, so only the mode-off side is exercised.
    KioskTestModeGuard off(false);
    EXPECT_FALSE(Kiosk_RegisterDosPrograms());
}

TEST(KioskUpstreamGateTest, FdcDirRegisterMatchesUpstreamOutsideKioskMode) {
    // FDC_DebugReadDIR computes bit 7 with the code port 3F7h runs (in this test machine the
    // port itself is answered by the IDE controller)
    KioskTestModeGuard restore(false);
    // A virtual door held open on A: (what a kiosk eject leaves) with DSKCHG already cleared
    FDC_NotifyDiskEject(0);
    imageDiskChange[0] = false;
    struct CloseDoor {
        ~CloseDoor() {
            FDC_NotifyDiskSwap(0, 0.0, false); // Door closed, no event pending (no disk is mounted)
            imageDiskChange[0] = false;
        }
    } close_door;

    Kiosk_SetModeActive(false);
    EXPECT_EQ(0x78u, FDC_DebugReadDIR(0)) << "outside kiosk mode bit 7 follows upstream (the DSKCHG latch only)";
    imageDiskChange[0] = true;
    EXPECT_EQ(0xF8u, FDC_DebugReadDIR(0));
    imageDiskChange[0] = false;
    Kiosk_SetModeActive(true);
    EXPECT_EQ(0xF8u, FDC_DebugReadDIR(0)) << "kiosk mode reports the open door as a disk change";
}

TEST(KioskUpstreamGateTest, AtapiMediaChangeKeepsUpstreamSenseOutsideKioskMode) {
    uint8_t sk = 0, asc = 0, ascq = 0;
    int loading_mode = -1;
    {
        // Outside kiosk mode the insertion and spin-up events leave the sense data alone,
        // as upstream does (the kiosk API call itself still sets NOT READY / NO MEDIUM)
        KioskTestModeGuard off(false);
        ASSERT_TRUE(KioskMediaBridge::NotifyATAPIMediaChange(3 /* Drive D: */, 250.0));
        AdvanceEmulatedPicTimeMs(135); // Past the insertion event (130 ms)
        ASSERT_TRUE(KioskMediaBridge::GetATAPISense(3, sk, asc, ascq, loading_mode));
        EXPECT_EQ(0x02u, sk);
        EXPECT_EQ(0x3Au, asc) << "upstream keeps MEDIUM NOT PRESENT until a command asks";
        AdvanceEmulatedPicTimeMs(135); // Past spin-up complete
        ASSERT_TRUE(KioskMediaBridge::GetATAPISense(3, sk, asc, ascq, loading_mode));
        EXPECT_EQ(0x02u, sk) << "no UNIT ATTENTION outside kiosk mode";
        EXPECT_EQ(0x3Au, asc);
    }
    {
        KioskTestModeGuard on(true);
        ASSERT_TRUE(KioskMediaBridge::NotifyATAPIMediaChange(3, 250.0));
        AdvanceEmulatedPicTimeMs(135);
        ASSERT_TRUE(KioskMediaBridge::GetATAPISense(3, sk, asc, ascq, loading_mode));
        EXPECT_EQ(0x04u, asc); // BECOMING READY
        AdvanceEmulatedPicTimeMs(135);
        ASSERT_TRUE(KioskMediaBridge::GetATAPISense(3, sk, asc, ascq, loading_mode));
        EXPECT_EQ(0x06u, sk); // UNIT ATTENTION
        EXPECT_EQ(0x28u, asc);
    }
}

#endif // defined(C_DEBUG) && defined(C_KIOSK)
