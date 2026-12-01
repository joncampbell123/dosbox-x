#include "config.h"

#if defined(C_KIOSK)

#include "kiosk_core.h"

KioskCore& KioskCore::Get() {
    static KioskCore core;
    return core;
}

// No member constructor may call any X::GetInstance(): for the process-wide core that re-enters
// Get()'s static initialization, which deadlocks
KioskCore::KioskCore()
    : m_library(m_db, m_jobs),
      m_usb(m_db),
      m_ctx{m_db, m_library, m_jobs, m_boot_injector, m_usb} {
}

KioskCore::~KioskCore() {
    // Before any member is destroyed: nothing may run against the library service or database
    // once they start going away. As at any static teardown, a running job finishes and queued
    // jobs are discarded.
    m_usb.Shutdown();
    m_jobs.StopAndJoin(/*keep_must_finish_jobs=*/false);
}

// The process-wide subsystems live in the process-wide core
KioskDatabase& KioskDatabase::GetInstance() { return KioskCore::Get().Context().db; }
KioskJobWorker& KioskJobWorker::GetInstance() { return KioskCore::Get().Context().jobs; }
KioskLibraryService& KioskLibraryService::GetInstance() { return KioskCore::Get().Context().library; }
BootInjector& BootInjector::GetInstance() { return KioskCore::Get().Context().boot_injector; }
KioskUsbBridge& KioskUsbBridge::GetInstance() { return KioskCore::Get().Context().usb; }

#endif // defined(C_KIOSK)
