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
// This is a non-owning view. KioskCore (kiosk_core.h) owns the subsystems, decides their
// construction and teardown order, and hands out this view; KioskCore::Get().Context() is the
// process-wide one, which each subsystem's GetInstance() also reaches.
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
