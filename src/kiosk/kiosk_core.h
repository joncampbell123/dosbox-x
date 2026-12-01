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
// construct a private core of their own (open its database on ":memory:"); it shares nothing
// with Get()'s.
//
// Teardown: ~KioskCore() stops the USB scan thread and joins the job worker before any member is
// destroyed, so a running job never outlives the library service and database it writes into.
// The members are then destroyed in reverse declaration order. KioskManager::Shutdown() remains
// the normal exit path and drains the worker first; this destructor is the backstop for static
// teardown and for private cores.
//
// Not yet isolated, so a private core must not use these:
//  - KioskLibraryService::StartImport() / StartMachineScan() queue their jobs on the process-wide
//    worker (KioskJobWorker::GetInstance()), which this core's destructor does not join;
//  - those jobs run ingest code (ArchiveImporter, ImageCrawler, SignatureMatcher), and the USB
//    bridge records media, through KioskDatabase::GetInstance(): the process-wide database.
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
