#ifndef DOSBOX_KIOSK_LIBRARY_SERVICE_H
#define DOSBOX_KIOSK_LIBRARY_SERVICE_H

#include "../ingest/archive_importer.h"
#include "../ingest/image_crawler.h"
#include <mutex>
#include <string>

class KioskDatabase;

struct MachineScanResult {
    std::string machine_id;
    std::string machine_name;  // Display name captured when the scan was requested
    bool success = false;
    ImageCrawler::CrawlSummary summary;
};

// Catalog-changing background work (archive imports, disk-image software scans), run on the
// KioskJobWorker so the UI thread never blocks on them. One import and one scan may be in
// flight at a time; the UI polls the Take*Result() calls each frame (main thread) and reports
// the outcome. Catalog views refresh through KioskDatabase's change generation.
//
// A scan never reads an image a guest has mounted: the job refuses a guest-pinned HDD, and
// KioskManager refuses to launch onto any image an in-flight scan targets, whichever machine
// requested the scan (launches and scan requests both run on the main thread, so no scan can
// be requested in the middle of a launch).
//
// The catalog database is passed in (KioskContext, Phase 9 step 3d-6). The job worker is still
// reached through KioskJobWorker::GetInstance(): the worker must be constructed after this
// service so static teardown joins it first (its jobs write into this object), and taking it
// as a constructor argument would build it first. Nothing in the types enforces that order;
// KioskManager's MakeCoreContext() and first-use order do. It moves in when the context owns
// both. Ingest code these jobs call (ImageCrawler, ArchiveImporter) still uses the database
// singleton, which is the same object.
class KioskLibraryService {
public:
    static KioskLibraryService& GetInstance();

    // False (and nothing queued) when an import is already in flight or the worker is down
    bool StartImport(const IngestOptions& opts);
    bool IsImportInFlight() const;               // Queued, running, or finished but not yet taken
    bool TakeImportResult(IngestResult& out);

    bool StartMachineScan(const std::string& machine_id, const std::string& machine_name);
    bool IsScanInFlight() const;
    bool IsScanRunning() const;                  // In flight and started (not waiting behind an import)
    std::string GetScanningMachineId() const;    // "" when no scan is in flight
    // True while a queued or running scan targets image_path (same image identity as the FAT
    // layer's lock: resolved path, case-folded on Windows)
    bool IsScanTargetingImage(const std::string& image_path) const;
    bool TakeScanResult(MachineScanResult& out);

    // Forgets in-flight bookkeeping after KioskJobWorker::Shutdown() (dropped or untaken jobs)
    void Reset();

    // Human-readable one-line outcome of a finished scan (toast text)
    static std::string DescribeScanResult(const MachineScanResult& result);

private:
    explicit KioskLibraryService(KioskDatabase& db) : m_db(db) {}
    KioskLibraryService(const KioskLibraryService&) = delete;
    KioskLibraryService& operator=(const KioskLibraryService&) = delete;

    KioskDatabase& m_db;
    mutable std::mutex m_mutex;
    bool m_import_in_flight = false;
    bool m_import_ready = false;
    IngestResult m_import_result;
    bool m_scan_in_flight = false;
    bool m_scan_started = false;
    bool m_scan_ready = false;
    std::string m_scan_machine_id;
    std::string m_scan_image_path;               // The machine's primary HDD when the scan was requested
    MachineScanResult m_scan_result;
};

#endif // DOSBOX_KIOSK_LIBRARY_SERVICE_H
