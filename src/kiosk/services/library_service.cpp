#include "config.h"

#if defined(C_KIOSK)

#include "library_service.h"
#include "job_worker.h"
#include "../kiosk_db.h"
#include "../fs/fat_volume.h"
#include "logging.h"

#include <cstdio>
#include <exception>
#include <utility>

bool KioskLibraryService::StartImport(const IngestOptions& opts) {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_import_in_flight) return false;
        m_import_in_flight = true;
        m_import_ready = false;
    }
    // innoextract is killed once shutdown begins, so a hung or long unpack cannot hold the exit
    // (the import fails without publishing anything). The stages after it run to completion. An
    // import still queued at shutdown runs with the token already set: a GOG installer fails at
    // once with "cancelled", while a ZIP or folder import (no innoextract) still completes.
    IngestOptions run_opts = opts;
    const std::function<bool()> caller_cancel = opts.should_cancel;
    run_opts.should_cancel = [this, caller_cancel]() {
        return m_jobs.IsStopping() || (caller_cancel && caller_cancel());
    };
    const bool queued = m_jobs.Submit("import", [this, run_opts]() {
        IngestResult res;
        try {
            res = ArchiveImporter::ImportArchive(m_db, run_opts);
        } catch (const std::exception& e) {
            res.success = false;
            res.error_message = std::string("Unexpected error during import: ") + e.what();
        } catch (...) {
            res.success = false;
            res.error_message = "Unknown exception during archive import";
        }
        std::lock_guard<std::mutex> lock(m_mutex);
        m_import_result = std::move(res); // Non-throwing: the in-flight flag always clears via ready
        m_import_ready = true;
    }, KioskJobWorker::JobKind::MUST_FINISH);
    if (!queued) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_import_in_flight = false;
    }
    return queued;
}

bool KioskLibraryService::IsImportInFlight() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_import_in_flight;
}

bool KioskLibraryService::TakeImportResult(IngestResult& out) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_import_ready) return false;
    out = std::move(m_import_result);
    m_import_result = IngestResult();
    m_import_ready = false;
    m_import_in_flight = false;
    return true;
}

bool KioskLibraryService::StartMachineScan(const std::string& machine_id, const std::string& machine_name) {
    if (machine_id.empty()) return false;
    // Resolved now, on the requesting (main) thread, so launches can be checked against it
    std::string image_path;
    MachineRecord mach;
    if (m_db.IsOpen() && m_db.GetMachine(machine_id, mach)) {
        image_path = mach.primary_hdd_path;
    }
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_scan_in_flight) return false;
        m_scan_in_flight = true;
        m_scan_started = false;
        m_scan_ready = false;
        m_scan_machine_id = machine_id;
        m_scan_image_path = image_path;
    }
    const bool queued = m_jobs.Submit("scan " + machine_id, [this, machine_id, machine_name, image_path]() {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_scan_started = true;
        }
        MachineScanResult res;
        res.machine_id = machine_id;
        res.machine_name = machine_name;
        try {
            if (image_path.empty()) {
                // No disk when the scan was requested: nothing the launch guard protects, so
                // never scan a path that appeared later
                res.success = false;
                res.summary.error_message = "the machine has no primary HDD image configured";
            } else if (KioskFileSectorDevice::IsPinnedForGuestSession(image_path)) {
                // A guest has this disk mounted: its writes would tear our reads
                res.success = false;
                res.summary.error_message = "the machine is running a session";
            } else {
                // Scans exactly the image the launch guard and pin check above cover
                res.success = ImageCrawler::ScanAndCatalogMachine(m_db, machine_id, "", res.summary, image_path);
            }
        } catch (const std::exception& e) {
            res.success = false;
            res.summary.error_message = std::string("Unexpected error during scan: ") + e.what();
        } catch (...) {
            res.success = false;
            res.summary.error_message = "Unknown exception during scan";
        }
        std::lock_guard<std::mutex> lock(m_mutex);
        m_scan_result = std::move(res);
        m_scan_ready = true;
    }, KioskJobWorker::JobKind::DROPPABLE);
    if (!queued) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_scan_in_flight = false;
        m_scan_machine_id.clear();
        m_scan_image_path.clear();
    }
    return queued;
}

bool KioskLibraryService::IsScanInFlight() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_scan_in_flight;
}

bool KioskLibraryService::IsScanRunning() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_scan_in_flight && m_scan_started && !m_scan_ready;
}

std::string KioskLibraryService::GetScanningMachineId() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_scan_in_flight ? m_scan_machine_id : std::string();
}

bool KioskLibraryService::IsScanTargetingImage(const std::string& image_path) const {
    std::string scanning;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_scan_in_flight) return false;
        scanning = m_scan_image_path;
    }
    return KioskFileSectorDevice::IsSameImage(scanning, image_path); // Resolves paths: outside the lock
}

bool KioskLibraryService::TakeScanResult(MachineScanResult& out) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_scan_ready) return false;
    out = std::move(m_scan_result);
    m_scan_result = MachineScanResult();
    m_scan_ready = false;
    m_scan_in_flight = false;
    m_scan_started = false;
    m_scan_machine_id.clear();
    m_scan_image_path.clear();
    return true;
}

void KioskLibraryService::Reset() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_import_in_flight = false;
    m_import_ready = false;
    m_import_result = IngestResult();
    m_scan_in_flight = false;
    m_scan_started = false;
    m_scan_ready = false;
    m_scan_machine_id.clear();
    m_scan_image_path.clear();
    m_scan_result = MachineScanResult();
}

std::string KioskLibraryService::DescribeScanResult(const MachineScanResult& result) {
    const ImageCrawler::CrawlSummary& s = result.summary;
    const char* name = result.machine_name.empty() ? result.machine_id.c_str() : result.machine_name.c_str();
    char buf[256];
    if (result.success) {
        if (s.newly_inserted > 0) {
            std::snprintf(buf, sizeof(buf), "Scanned '%s': +%d new title%s (%d icon%s)",
                          name, s.newly_inserted, s.newly_inserted == 1 ? "" : "s",
                          s.icons_extracted, s.icons_extracted == 1 ? "" : "s");
        } else if (s.skipped_duplicates > 0 && s.failed_icon_updates > 0) {
            std::snprintf(buf, sizeof(buf), "Scanned '%s': %d already cataloged (%d icon update%s failed)",
                          name, s.skipped_duplicates, s.failed_icon_updates, s.failed_icon_updates == 1 ? "" : "s");
        } else if (s.skipped_duplicates > 0) {
            std::snprintf(buf, sizeof(buf), "Scanned '%s': all %d title%s already cataloged",
                          name, s.skipped_duplicates, s.skipped_duplicates == 1 ? "" : "s");
        } else {
            std::snprintf(buf, sizeof(buf), "Scanned '%s': no new software found", name);
        }
        return buf;
    }
    if (s.newly_inserted > 0 && s.failed_inserts > 0) {
        std::snprintf(buf, sizeof(buf), "Scanned '%s': +%d added, %d failed to save",
                      name, s.newly_inserted, s.failed_inserts);
        return buf;
    }
    return "Scan failed: " + s.error_message;
}

#endif // defined(C_KIOSK)
