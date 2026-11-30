#include "config.h"

#if defined(C_KIOSK)

// Background-job polling (imports / software scans) and their toasts.

#include "../view_carousel.h"
#include "../kiosk_ui.h"
#include "../../services/library_service.h"
#include "logging.h"
#include "imgui.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <sstream>

void ViewCarousel::PollBackgroundJobs() {
    KioskLibraryService& svc = KioskLibraryService::GetInstance();
    KioskUI& ui = KioskUI::GetInstance();
    // An import and the scan queued behind it can both finish before the next frame; the toast
    // shows one message at a time, so report them together rather than letting one replace the other
    std::string toast;
    float toast_sec = 0.0f;

    IngestResult done_res;
    if (svc.TakeImportResult(done_res)) {
        if (done_res.success) {
            ui.InvalidateCatalogCache();
            toast = "Imported '" + done_res.title + "' (" + done_res.archetype_id + ")";
            toast_sec = 3.0f;
            m_import_path_buf[0] = '\0';
            m_import_status_msg.clear();
            m_show_import_modal = false;
        } else {
            m_import_status_msg = "Import failed: " + done_res.error_message;
            toast = m_import_status_msg;
            toast_sec = 4.0f;
        }
    }

    MachineScanResult scan;
    if (svc.TakeScanResult(scan)) {
        toast += (toast.empty() ? "" : "\n") + KioskLibraryService::DescribeScanResult(scan);
        toast_sec = (toast_sec > 0.0f) ? 6.0f : 4.0f;
    }

    if (!toast.empty()) {
        ui.QueueToast(toast, toast_sec); // After any toast already showing, never over it
    }
}

std::string ViewCarousel::ScanButtonLabel(const std::string& machine_id, const std::string& idle_label) const {
    // idle_label carries a "###id" suffix; keeping it stable keeps gamepad nav focus while the text changes
    const KioskLibraryService& svc = KioskLibraryService::GetInstance();
    if (svc.GetScanningMachineId() != machine_id) return idle_label;
    const size_t id_pos = idle_label.find("###");
    const std::string id = (id_pos == std::string::npos) ? std::string() : idle_label.substr(id_pos);
    return (svc.IsScanRunning() ? "Scanning..." : "Queued...") + id;
}

void ViewCarousel::StartMachineScanWithToast(const std::string& machine_id, const std::string& machine_name) {
    KioskLibraryService& svc = KioskLibraryService::GetInstance();
    const bool behind_import = svc.IsImportInFlight();
    if (!svc.StartMachineScan(machine_id, machine_name)) {
        KioskUI::GetInstance().ShowToast("Could not start the scan.", 4.0f);
        return;
    }
    KioskUI::GetInstance().ShowToast(behind_import
                                         ? "Scan of '" + machine_name + "' queued behind the running import."
                                         : "Scanning '" + machine_name + "' for software...",
                                     3.0f);
}

#endif // defined(C_KIOSK)
