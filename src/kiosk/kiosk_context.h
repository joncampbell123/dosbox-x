#ifndef DOSBOX_KIOSK_CONTEXT_H
#define DOSBOX_KIOSK_CONTEXT_H

class KioskDatabase;
class KioskLibraryService;
class KioskJobWorker;
class BootInjector;
class KioskUsbBridge;

// The kiosk's core subsystems, handed to code that needs them instead of each call site reaching
// for its own GetInstance() (Phase 9 step 3d-6). Layering: host -> db -> services -> ui.
//
// For now this is a non-owning view: the subsystems are still the function-local singletons, and
// KioskManager::GetContext() returns references to them. Members are listed in construction
// order; static teardown runs in reverse, so the job worker is joined before the library service
// and database it writes into are destroyed. That order holds when KioskManager is constructed
// first (it builds the context before anything else); code that calls a subsystem's
// GetInstance() earlier still picks its own order. A later step moves ownership into the context
// itself, at which point the GetInstance() accessors go away.
//
// A const KioskContext is not read-only access: the members are non-const references, and the
// subsystems are used through them as normal.
struct KioskContext {
    KioskDatabase& db;
    KioskLibraryService& library;
    KioskJobWorker& jobs;
    BootInjector& boot_injector;
    KioskUsbBridge& usb;
};

#endif // DOSBOX_KIOSK_CONTEXT_H
