#ifndef DOSBOX_KIOSK_CORE_H
#define DOSBOX_KIOSK_CORE_H

#include "kiosk_context.h"
#include "kiosk_db.h"
#include "services/job_worker.h"
#include "services/library_service.h"
#include "machine/boot_injector.h"
#include "ingest/usb_bridge.h"

// Owns the kiosk's core subsystems (Phase 9 step 3d-6) and hands them out as a KioskContext.
//
// Get() is the process-wide core: a function-local static, built on the first call to Get() or
// to any of the five subsystems' GetInstance() accessors, which forward to it. Tests can also
// construct a private core of their own (open its database on ":memory:"); its subsystem objects
// are separate from Get()'s, with the shared dependencies listed below.
//
// Teardown: ~KioskCore() stops the USB scan thread and joins the job worker before any member is
// destroyed, so a running job never outlives this core's library service and database. A private
// core does not own the process-wide database that its ingest jobs write to (below).
// The members are then destroyed in reverse declaration order. KioskManager::Shutdown() remains
// the normal exit path and drains the worker first; this destructor is the backstop for static
// teardown and for private cores.
//
// Not yet isolated on a private core:
//  - import and scan jobs (KioskLibraryService::StartImport() / StartMachineScan()) run ingest
//    code (ArchiveImporter, ImageCrawler, SignatureMatcher) that uses
//    KioskDatabase::GetInstance(), so they write to the process-wide database;
//  - the USB bridge posts its toasts to KioskNotices and ejects guest drives through
//    DriveManager, both process-wide;
//  - the USB bridge inspects CUE sheets through MediaInspector::InspectMediaFile(), which checks
//    the process-wide bridge's active volumes (KioskUsbBridge::GetInstance()) to decide whether
//    to read the referenced BIN's volume label, so the stored label can depend on global state.
class KioskCore {
public:
    static KioskCore& Get();

    KioskCore();
    ~KioskCore();
    KioskCore(const KioskCore&) = delete;
    KioskCore& operator=(const KioskCore&) = delete;

    const KioskContext& Context() const { return m_ctx; }

private:
    // Declaration order is construction order
    KioskDatabase m_db;
    KioskJobWorker m_jobs;
    KioskLibraryService m_library;
    BootInjector m_boot_injector;
    KioskUsbBridge m_usb;
    const KioskContext m_ctx;
};

#endif // DOSBOX_KIOSK_CORE_H
