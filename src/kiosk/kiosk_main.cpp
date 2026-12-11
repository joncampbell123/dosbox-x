#include "config.h"

#if defined(C_KIOSK)

#include "kiosk_main.h"
#include "kiosk_core.h"
#include "kiosk_db.h"
#include "kiosk_frontend.h"
#include "kiosk_host.h"
#include "ingest/usb_bridge.h"
#include "ingest/archive_importer.h"
#include "ingest/media_inspector.h"
#include "machine/archetypes.h"
#include "machine/config_synthesizer.h"
#include "machine/boot_injector.h"
#include "fs/fat_volume.h"
#include "services/job_worker.h"
#include "services/library_service.h"
#include "emu_bridge/kiosk_media_bridge.h"
#include "control.h"
#include "dosbox.h"
#include "logging.h"
#include "programs.h"
#include "SDL.h"

#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <fstream>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

extern void Kiosk_PumpPreBootFrame(void);

// Z:\SYSTEM\KIOSKLCK.COM: emitted by ConfigSynthesizer right before an INTEGRATED_DOS catalog launch.
// Engages the one-way host-program lock (see Kiosk_IsHostReachingProgram in kiosk_types.h).
class KIOSKLCK : public Program {
public:
    void Run(void) override {
        if (KioskManager::GetInstance().IsKioskModeActive()) {
            Kiosk_EngageHostProgramLock();
            LOG_MSG("KIOSK: Host-reaching Z:\\ programs locked for this game session.");
        }
    }
};

static void KIOSKLCK_ProgramStart(Program** make) {
    *make = new KIOSKLCK;
}

// Called from upstream's Add_VFiles at DOS init. Only a kiosk session runs KIOSKLCK.COM, so a
// kiosk build without -kiosk-mode keeps upstream's Z: (the mode is set before DOS init).
bool Kiosk_RegisterDosPrograms(void) {
    if (!Kiosk_IsModeActive()) return false;
    PROGRAMS_MakeFile(kKioskLockProgramName, KIOSKLCK_ProgramStart, kKioskLockProgramVfsDir);
    return true;
}

namespace {
// Set when a guest OS boots; the next DOS kernel boot is then a reset of that guest
bool kiosk_guest_reboot_pending = false;

void KioskGuestOsBootEvent(Section* /*sec*/) { Kiosk_NoteGuestOsBoot(); }
void KioskDosKernelBootEvent(Section* /*sec*/) { Kiosk_OnDosKernelBoot(); }
} // anonymous namespace

void Kiosk_InstallRebootHooks(void) {
    static bool installed = false;
    if (installed) return;
    installed = true;
    AddVMEventFunction(VM_EVENT_GUEST_OS_BOOT, AddVMEventFunctionFuncPair(KioskGuestOsBootEvent));
    AddVMEventFunction(VM_EVENT_DOS_BOOT, AddVMEventFunctionFuncPair(KioskDosKernelBootEvent));
}

void Kiosk_NoteGuestOsBoot(void) {
    if (Kiosk_IsModeActive()) kiosk_guest_reboot_pending = true;
}

bool Kiosk_OnDosKernelBoot(void) {
    if (!kiosk_guest_reboot_pending) return false;
    LOG_MSG("KIOSK: Guest reset through the BIOS POST; rebuilding [autoexec] from the live drives.");
    Kiosk_PrepareInSessionReboot(/*guest_kernel_was_disabled=*/true);
    return true;
}

void Kiosk_PrepareInSessionReboot(bool guest_kernel_was_disabled) {
    kiosk_guest_reboot_pending = false;
    if (!Kiosk_IsModeActive()) return;
    const std::string live_a = KioskMediaBridge::GetActiveDiskPath(0);
    const std::string live_b = KioskMediaBridge::GetActiveDiskPath(1);
    const std::string live_d = KioskMediaBridge::GetActiveDiskPath(3);
    const std::string live_e = KioskMediaBridge::GetActiveDiskPath(4);
    std::string reboot_autoexec;
    if (KioskManager::GetInstance().BuildInSessionRebootAutoexec(reboot_autoexec, live_a, live_b, live_d, live_e)) {
        Section_line* autoexec_sec = static_cast<Section_line*>(control->GetSection("autoexec"));
        if (autoexec_sec != NULL) {
            autoexec_sec->data = reboot_autoexec;
            LOG_MSG("KIOSK: Updated in-session reboot [autoexec] from live drive state (A='%s', D='%s').",
                    live_a.c_str(), live_d.c_str());
        }
    }
    /* The reboot drops ejected floppies; a booted guest's DOS kernel has no files on them */
    if (guest_kernel_was_disabled) KioskMediaBridge::DiscardEjectedMedia();
}

static const char* KioskStateName(KioskState state) {
    switch (state) {
        case KioskState::DISABLED:                return "DISABLED";
        case KioskState::STATE_KIOSK_BOOT:        return "STATE_KIOSK_BOOT";
        case KioskState::STATE_COUNTDOWN_IDLE:    return "STATE_COUNTDOWN_IDLE";
        case KioskState::STATE_SHELL_INTERACTIVE: return "STATE_SHELL_INTERACTIVE";
        case KioskState::STATE_SYNTHESIZE_LAUNCH: return "STATE_SYNTHESIZE_LAUNCH";
        case KioskState::STATE_EMULATION_RUNNING: return "STATE_EMULATION_RUNNING";
        case KioskState::STATE_RUNTIME_OVERLAY:   return "STATE_RUNTIME_OVERLAY";
        default:                                  return "UNKNOWN";
    }
}

// The kiosk lifecycle in one place. Initialize() resets to STATE_KIOSK_BOOT and Shutdown()
// to DISABLED unconditionally; every other change must be listed here.
bool KioskManager::IsLegalTransition(KioskState from, KioskState to) {
    if (to == KioskState::DISABLED) return true; // Appliance exit / shutdown from anywhere
    switch (from) {
        case KioskState::STATE_KIOSK_BOOT:
            return to == KioskState::STATE_COUNTDOWN_IDLE || to == KioskState::STATE_SHELL_INTERACTIVE ||
                   to == KioskState::STATE_SYNTHESIZE_LAUNCH; // boot_timeout_sec == 0: immediate default boot
        case KioskState::STATE_COUNTDOWN_IDLE:
            return to == KioskState::STATE_SHELL_INTERACTIVE || to == KioskState::STATE_SYNTHESIZE_LAUNCH;
        case KioskState::STATE_SHELL_INTERACTIVE:
            return to == KioskState::STATE_SYNTHESIZE_LAUNCH;
        case KioskState::STATE_SYNTHESIZE_LAUNCH:
            return to == KioskState::STATE_EMULATION_RUNNING || to == KioskState::STATE_SHELL_INTERACTIVE;
        case KioskState::STATE_EMULATION_RUNNING:
            return to == KioskState::STATE_RUNTIME_OVERLAY || to == KioskState::STATE_SHELL_INTERACTIVE;
        case KioskState::STATE_RUNTIME_OVERLAY:
            return to == KioskState::STATE_EMULATION_RUNNING || to == KioskState::STATE_SHELL_INTERACTIVE;
        case KioskState::DISABLED:
        default:
            return false; // Only Initialize() leaves DISABLED
    }
}

bool KioskManager::TryTransition(KioskState to) {
    KioskState cur = m_state.load();
    while (true) {
        if (!IsLegalTransition(cur, to)) {
            LOG_MSG("KIOSK: Rejected state transition %s -> %s", KioskStateName(cur), KioskStateName(to));
            return false;
        }
        if (m_state.compare_exchange_weak(cur, to)) return true;
    }
}

bool KioskManager::TryTransitionFrom(KioskState from, KioskState to) {
    if (!IsLegalTransition(from, to)) return false;
    KioskState expected = from;
    return m_state.compare_exchange_strong(expected, to);
}

KioskManager::KioskManager(const KioskContext& ctx)
    : m_ctx(ctx),
      m_state(KioskState::DISABLED),
      m_overlay_mod_scancode(SDL_SCANCODE_F12),
      m_overlay_key_sym(SDLK_d),
      m_overlay_chord_latched(false),
      m_watchdog_timer(30.0f),
      m_initialized(false),
      m_kiosk_active(false),
      m_skip_countdown(false),
      m_exit_requested(false),
      m_last_shutdown_reason(KioskShutdownReason::NONE),
      m_completed_sessions(0) {
}

KioskManager& KioskManager::GetInstance() {
    // KioskCore::Get() runs first, so the core is destroyed after the manager
    static KioskManager instance(KioskCore::Get().Context());
    return instance;
}

KioskManager::~KioskManager() {
    // Static teardown: the frontend's own statics may already be gone, so never call into it.
    // The normal exit path (sdlmain) has already run Shutdown() with the frontend attached.
    m_frontend = nullptr;
    Shutdown();
}

void KioskManager::CleanupSessionArtifactsLocked(bool remove_runtime_dir) {
    bool had_artifacts = false;
    if (!m_active_dispatch_image_path.empty()) {
        m_ctx.boot_injector.CleanupDispatchVolume(m_active_dispatch_image_path);
        m_active_dispatch_image_path.clear();
        had_artifacts = true;
    }
    if (!m_session_conf_path.empty()) {
        KioskHost::RemoveFile(m_session_conf_path);
        m_session_conf_path.clear();
        had_artifacts = true;
    }
    if (remove_runtime_dir || had_artifacts) {
        KioskHost::RemoveSessionRuntimeDirIfEmpty();
    }
}

bool KioskManager::Initialize(const std::string& db_path, const std::string& base_conf) {
    LOG_MSG("KIOSK: Initializing DOSBox-X Kiosk Subsystems (%s)...",
            KioskHost::GetHostProfileDisplayName(KioskHost::DetectHostProfile()));

    // 0. Ensure cross-platform Kiosk data directory hierarchy exists
    KioskHost::EnsureDataDirectories();

    // 1. Initialize SQLite Catalog Database (preserve existing open DB if db_path is empty during tests)
    if (!db_path.empty() || !m_ctx.db.IsOpen()) {
        const std::string resolved_db = db_path.empty()
                                            ? KioskDatabase::GetDefaultDatabasePath()
                                            : db_path;
        if (!m_ctx.db.Open(resolved_db)) {
            LOG_MSG("KIOSK: Warning: Failed to open catalog DB '%s', falling back to in-memory database", resolved_db.c_str());
            if (!m_ctx.db.Open(":memory:")) {
                LOG_MSG("KIOSK: Error: Failed to open in-memory fallback catalog database");
            }
        }
        // The library is empty and nothing will persist: say so rather than look like data loss.
        // Kept short: a toast is one line and must fit the smallest (640 px) window.
        if (m_ctx.db.IsFallbackInMemory()) {
            KioskNotices::Post(std::string("Library unavailable: ") +
                                   KioskDatabase::DescribeFallback(m_ctx.db.GetFallbackReason()) +
                                   ". Changes won't be saved.",
                               12.0f);
        }
        // A damaged catalog (power cut, bad sector) was replaced while opening; the damaged
        // file is kept beside it for repair (see the log for its name)
        switch (m_ctx.db.GetRecoveryNote().kind) {
        case KioskDbRecovery::RESTORED_BACKUP:
            KioskNotices::Post("Library restored from the last backup; recent changes may be lost.", 12.0f);
            break;
        case KioskDbRecovery::RESET: {
            const KioskDbRecoveryNote note = m_ctx.db.GetRecoveryNote();
            KioskNotices::Post(!note.damaged_copy.empty()     ? "Library was damaged and has been reset; the old file is kept."
                               : !note.damaged_backup.empty() ? "Library backup was damaged; started a new library."
                                                              : "Library file was missing; started a new library.",
                               12.0f);
            break;
        }
        case KioskDbRecovery::NONE:
            break;
        }
        // The appliance's data partition could not be checked or mounted: the catalog and
        // everything else land on the RAM overlay and vanish at power-off
        const std::string data_notice = KioskHost::GetApplianceDataNotice();
        if (!data_notice.empty()) {
            LOG_MSG("KIOSK: Data partition unavailable (%s); nothing will be saved", data_notice.c_str());
            KioskNotices::Post("Data partition unavailable (" + data_notice + "); nothing will be saved.", 15.0f);
        } else if (KioskHost::IsApplianceDataRepairPending()) {
            LOG_MSG("KIOSK: The data partition was repaired at boot; files it could not save are in lost+found");
            // Claimed (marked announced) only as the UI displays it: a session that re-execs into
            // a game first never claims it, and the hub after the game posts it again. A failed
            // claim (another session announced it, or the marker cannot be written) shows nothing.
            KioskNotices::Post("Data partition repaired after damage; some files may be lost.", 15.0f,
                               []() { return KioskHost::MarkApplianceDataRepairAnnounced(); });
        }
    }

    // 1a. Journal recovery of a Mode B injection interrupted between its catalog commit and its
    // FAT commit point asks the catalog whether the item was published (roll forward or back)
    {
        KioskDatabase* db = &m_ctx.db;
        KioskFileSectorDevice::SetJournalOwnerResolver([db](const std::string& tag) {
            return KioskCatalogJournalOwnerState(*db, tag);
        });
    }

    // 1b. Purge any stale removable USB records from previous sessions and start USB bridge
    m_ctx.db.PurgeStaleRemovableUsbMedia();
    const bool enable_live_usb_poll = (control == nullptr || !control->opt_test);
    m_ctx.usb.Initialize("", enable_live_usb_poll);
    KioskHost::NotifySystemdReady();

    // 2. Load global Kiosk configuration from catalog_db
    KioskConfigRecord loaded_cfg;
    if (!m_ctx.db.GetConfig(loaded_cfg)) {
        loaded_cfg = KioskConfigRecord();
    }

    // 3. Initialize the UI context (headless phase; the window attaches later)
    if (m_frontend != nullptr) {
        if (!m_frontend->InitializeHeadless(*this)) {
            LOG_MSG("KIOSK: Warning: UI headless initialization failed");
        }
        m_frontend->OnCatalogChanged();
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        CleanupSessionArtifactsLocked();
        m_config = loaded_cfg;
        UpdateParsedOverlayHotkeyLocked();
        m_base_conf_path = base_conf;
        m_watchdog_timer = m_skip_countdown.load() ? 0.0f : static_cast<float>(m_config.boot_timeout_sec);
        m_launch_ctx = LaunchContext();
        m_last_synthesized_conf.clear();
        m_initialized = true;
    }

    m_exit_requested.store(false);
    m_last_shutdown_reason.store(KioskShutdownReason::NONE);
    m_completed_sessions.store(0);
    m_state.store(KioskState::STATE_KIOSK_BOOT); // Deliberate reset: (re)initialization starts the lifecycle

    LOG_MSG("KIOSK: Subsystems initialized successfully (SQLite %s, UI %s).",
            m_ctx.db.GetSQLiteVersion().c_str(),
            m_frontend != nullptr ? m_frontend->GetToolkitVersion().c_str() : "headless");

    if (m_skip_countdown.load()) {
        TryTransition(KioskState::STATE_SHELL_INTERACTIVE);
        LOG_MSG("KIOSK: Entering STATE_SHELL_INTERACTIVE (--kiosk-skip-countdown active)");
    } else if (loaded_cfg.boot_timeout_sec > 0) {
        TryTransition(KioskState::STATE_COUNTDOWN_IDLE);
        LOG_MSG("KIOSK: Entering STATE_COUNTDOWN_IDLE (Watchdog: %ds, Action: %s)",
                loaded_cfg.boot_timeout_sec, loaded_cfg.default_boot_action.c_str());
    } else {
        TriggerDefaultBootAction();
    }

    return true;
}

void KioskManager::RunMainLoop() {
    LOG_MSG("KIOSK: Entering Kiosk Main Loop (State: %d)", static_cast<int>(m_state.load()));

    const bool headless_or_auto_exit =
        (control != nullptr && (control->opt_exit || control->opt_test || control->opt_nogui)) ||
        m_frontend == nullptr || !m_frontend->HasDisplay();

    if (headless_or_auto_exit) {
        KioskState cur = m_state.load();
        if (cur == KioskState::STATE_COUNTDOWN_IDLE || cur == KioskState::STATE_SHELL_INTERACTIVE) {
            TriggerDefaultBootAction();
        }
        if (m_state.load() == KioskState::STATE_SYNTHESIZE_LAUNCH && !m_exit_requested.load()) {
            std::string conf;
            SynthesizeAndPrepareLaunch(conf);
        }
    } else {
        m_frontend->OnPreBootLoopBegin();
        uint32_t last_ticks = SDL_GetTicks();
        while (!m_exit_requested.load()) {
            KioskState cur = m_state.load();
            if (cur == KioskState::STATE_SYNTHESIZE_LAUNCH) {
                std::string conf;
                if (SynthesizeAndPrepareLaunch(conf)) {
                    break;
                }
                cur = m_state.load();
            }
            if (cur != KioskState::STATE_COUNTDOWN_IDLE && cur != KioskState::STATE_SHELL_INTERACTIVE) {
                break;
            }

            uint32_t now_ticks = SDL_GetTicks();
            float delta_sec = (now_ticks >= last_ticks)
                                  ? (static_cast<float>(now_ticks - last_ticks) / 1000.0f)
                                  : 0.016f;
            last_ticks = now_ticks;

            if (cur == KioskState::STATE_COUNTDOWN_IDLE) {
                UpdateWatchdog(delta_sec);
            }

            m_ctx.usb.PollEventsNonBlocking();
            KioskHost::PingSystemdWatchdog();
            Kiosk_PumpPreBootFrame();
        }
        m_frontend->OnPreBootLoopEnd();
    }
}

void KioskManager::Shutdown() {
    // Guest no longer has the HDD mounted. The pin is process-wide, so release it only if this
    // manager took it: tearing down another manager never drops the running session's pin.
    if (m_holds_guest_pin.exchange(false)) {
        KioskFileSectorDevice::ReleaseGuestSessionPin();
    }
    bool was_init = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        // A never-initialized manager has no business with the shared session runtime directory
        CleanupSessionArtifactsLocked(m_initialized);
        was_init = m_initialized;
        m_initialized = false;
    }

    if (was_init) {
        LOG_MSG("KIOSK: Shutting down Kiosk Subsystems...");
        KioskHost::NotifySystemdStopping();
        m_ctx.usb.Shutdown();
        m_ctx.jobs.Shutdown(); // Finishes imports (drops queued scans) before the DB closes
        m_ctx.library.Reset();
        if (m_frontend != nullptr) {
            m_frontend->Shutdown();
        }
        KioskFileSectorDevice::SetJournalOwnerResolver(nullptr); // Its catalog is closing
        m_ctx.db.Close();
        m_state.store(KioskState::DISABLED); // Deliberate reset: subsystems are gone
        SetKioskModeActive(false);
        m_skip_countdown.store(false);
    }
}

KioskConfigRecord KioskManager::GetConfig() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_config;
}

bool KioskManager::ReloadConfig() {
    KioskConfigRecord loaded_cfg;
    if (!m_ctx.db.IsOpen() || !m_ctx.db.GetConfig(loaded_cfg)) {
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_config = loaded_cfg;
        UpdateParsedOverlayHotkeyLocked();
    }
    return true;
}

float KioskManager::GetWatchdogRemainingSec() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_watchdog_timer;
}

void KioskManager::SetWatchdogRemainingSec(float sec) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_watchdog_timer = (sec < 0.0f) ? 0.0f : sec;
}

void KioskManager::UpdateWatchdog(float delta_sec) {
    if (m_state.load() != KioskState::STATE_COUNTDOWN_IDLE) {
        return;
    }
    if (delta_sec <= 0.0f) {
        return;
    }

    bool expired = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_watchdog_timer -= delta_sec;
        if (m_watchdog_timer <= 0.0f) {
            m_watchdog_timer = 0.0f;
            expired = true;
        }
    }

    if (expired) {
        LOG_MSG("KIOSK: Watchdog timer expired; triggering default boot action.");
        TriggerDefaultBootAction();
    }
}

void KioskManager::CancelWatchdog() {
    if (TryTransitionFrom(KioskState::STATE_COUNTDOWN_IDLE, KioskState::STATE_SHELL_INTERACTIVE)) {
        LOG_MSG("KIOSK: Watchdog countdown cancelled by user input; transitioning to STATE_SHELL_INTERACTIVE.");
    }
}

bool KioskManager::IsIntentionalUserInput(const SDL_Event& event) {
    switch (event.type) {
        case SDL_KEYDOWN:
        case SDL_MOUSEBUTTONDOWN:
        case SDL_MOUSEWHEEL:
        case SDL_CONTROLLERBUTTONDOWN:
        case SDL_JOYBUTTONDOWN:
            return true;

        case SDL_MOUSEMOTION:
            return (std::abs(event.motion.xrel) >= 5 || std::abs(event.motion.yrel) >= 5);

        case SDL_CONTROLLERAXISMOTION:
            return (std::abs(static_cast<int>(event.caxis.value)) > 8000);

        case SDL_JOYAXISMOTION:
            return (std::abs(static_cast<int>(event.jaxis.value)) > 8000);

        default:
            return false;
    }
}

bool KioskManager::HandlePreBootInputEvent(const SDL_Event& event) {
    if (event.type == SDL_QUIT) {
        RequestApplianceExit();
        return true;
    }

    if (event.type == SDL_CONTROLLERDEVICEADDED || event.type == SDL_CONTROLLERDEVICEREMOVED ||
        event.type == SDL_JOYDEVICEADDED || event.type == SDL_JOYDEVICEREMOVED) {
        if (m_frontend != nullptr) {
            m_frontend->OnInputDeviceEvent(event);
        }
        return false;
    }

    KioskState cur = m_state.load();
    if (cur == KioskState::STATE_COUNTDOWN_IDLE) {
        if (IsIntentionalUserInput(event)) {
            CancelWatchdog();
            return true;
        }
    }
    return false;
}

void KioskManager::UpdateParsedOverlayHotkeyLocked() {
    int mod_sc = SDL_SCANCODE_F12;
    int key_sym = SDLK_d;

    const std::string& spec = m_config.overlay_hotkey;
    if (!spec.empty()) {
        std::string upper = spec;
        for (size_t i = 0; i < upper.size(); ++i) {
            if (upper[i] >= 'a' && upper[i] <= 'z') {
                upper[i] = static_cast<char>(upper[i] - 'a' + 'A');
            }
        }
        size_t plus = upper.find('+');
        if (plus != std::string::npos) {
            std::string mod_str = upper.substr(0, plus);
            std::string key_str = upper.substr(plus + 1);
            if (mod_str == "F12") mod_sc = SDL_SCANCODE_F12;
            else if (mod_str == "F11") mod_sc = SDL_SCANCODE_F11;
            else if (mod_str == "F10") mod_sc = SDL_SCANCODE_F10;
            else if (mod_str == "CTRL") mod_sc = SDL_SCANCODE_LCTRL;
            else if (mod_str == "ALT") mod_sc = SDL_SCANCODE_LALT;

            if (key_str.size() == 1 && key_str[0] >= 'A' && key_str[0] <= 'Z') {
                key_sym = static_cast<int>(SDLK_a + (key_str[0] - 'A'));
            }
        } else if (upper.size() >= 2 && upper[0] == 'F') {
            int fnum = std::atoi(upper.c_str() + 1);
            if (fnum >= 1 && fnum <= 12) {
                mod_sc = SDL_SCANCODE_UNKNOWN;
                key_sym = static_cast<int>(SDLK_F1 + (fnum - 1));
            }
        }
    }

    m_overlay_mod_scancode.store(mod_sc);
    m_overlay_key_sym.store(key_sym);
}

bool KioskManager::IsOverlayHotkeyEvent(const SDL_Event& event, const uint8_t* kb_state) const {
    if (event.type == SDL_CONTROLLERBUTTONDOWN &&
        event.cbutton.button == SDL_CONTROLLER_BUTTON_GUIDE) {
        return true;
    }

    const int custom_mod = m_overlay_mod_scancode.load();
    const int custom_key = m_overlay_key_sym.load();

    // Track whether any multi-key chord is currently held so that two queued
    // KEYDOWN events in the same SDL pump cannot toggle the overlay twice.
    bool any_chord_held = false;
    if (kb_state != nullptr) {
        const bool f12_d_held = (kb_state[SDL_SCANCODE_F12] != 0 && kb_state[SDL_SCANCODE_D] != 0);
        const bool f11_o_held = (kb_state[SDL_SCANCODE_F11] != 0 && kb_state[SDL_SCANCODE_O] != 0);
        bool custom_chord_held = false;
        if (custom_mod > 0 && custom_mod < SDL_NUM_SCANCODES && custom_key != SDLK_UNKNOWN) {
            const SDL_Scancode custom_key_sc = SDL_GetScancodeFromKey(static_cast<SDL_Keycode>(custom_key));
            if (custom_key_sc > 0 && custom_key_sc < SDL_NUM_SCANCODES) {
                custom_chord_held = (kb_state[custom_mod] != 0 && kb_state[custom_key_sc] != 0);
            }
        }
        any_chord_held = f12_d_held || f11_o_held || custom_chord_held;
    }

    if (!any_chord_held) {
        m_overlay_chord_latched.store(false);
    }

    if (event.type != SDL_KEYDOWN || event.key.repeat != 0) {
        return false;
    }

    const SDL_Keycode sym = event.key.keysym.sym;

    // Built-in default (F12+D) and disk-swapper alias (F11+O), tolerant of key press order
    if (kb_state != nullptr) {
        const bool is_f12_d =
            (sym == SDLK_d && kb_state[SDL_SCANCODE_F12]) ||
            (sym == SDLK_F12 && kb_state[SDL_SCANCODE_D]);
        const bool is_f11_o =
            (sym == SDLK_o && kb_state[SDL_SCANCODE_F11]) ||
            (sym == SDLK_F11 && kb_state[SDL_SCANCODE_O]);
        if (is_f12_d || is_f11_o) {
            return !m_overlay_chord_latched.exchange(true);
        }
    }

    // Configurable kiosk_config.overlay_hotkey
    if (static_cast<int>(sym) == custom_key) {
        if (custom_mod == SDL_SCANCODE_UNKNOWN) {
            return true;
        }
        if (kb_state != nullptr && custom_mod > 0 && custom_mod < SDL_NUM_SCANCODES && kb_state[custom_mod]) {
            return !m_overlay_chord_latched.exchange(true);
        }
    }
    if (kb_state != nullptr && custom_mod > 0 && custom_mod < SDL_NUM_SCANCODES &&
        event.key.keysym.scancode == static_cast<SDL_Scancode>(custom_mod) &&
        custom_key != SDLK_UNKNOWN) {
        const SDL_Scancode custom_key_sc = SDL_GetScancodeFromKey(static_cast<SDL_Keycode>(custom_key));
        if (custom_key_sc > 0 && custom_key_sc < SDL_NUM_SCANCODES && kb_state[custom_key_sc]) {
            return !m_overlay_chord_latched.exchange(true);
        }
    }
    return false;
}

LaunchContext KioskManager::ResolveDefaultBootContext() const {
    KioskConfigRecord cfg;
    if (!m_ctx.db.IsOpen() || !m_ctx.db.GetConfig(cfg)) {
        std::lock_guard<std::mutex> lock(m_mutex);
        cfg = m_config;
    }

    LaunchContext ctx;
    KioskDatabase& db = m_ctx.db;

    if (cfg.default_boot_action == "SPECIFIC_MACHINE" && !cfg.default_target_uuid.empty()) {
        MachineRecord mach;
        if (db.GetMachine(cfg.default_target_uuid, mach)) {
            ctx.machine_id = mach.id;
            ctx.is_real_hdd_boot = (mach.boot_mode == BootMode::REAL_HDD_BOOT);
            return ctx;
        }
        LOG_MSG("KIOSK: Default target machine '%s' not found; falling back to DEFAULT_DOSBOX.",
                cfg.default_target_uuid.c_str());
    } else if (cfg.default_boot_action == "SPECIFIC_ITEM" && !cfg.default_target_uuid.empty()) {
        CatalogItemRecord item;
        if (db.GetItem(cfg.default_target_uuid, item)) {
            ctx.catalog_item_id = item.id;
            ctx.machine_id = item.machine_id;
            MachineRecord mach;
            if (db.GetMachine(item.machine_id, mach)) {
                ctx.is_real_hdd_boot = (mach.boot_mode == BootMode::REAL_HDD_BOOT);
            }
            return ctx;
        }
        LOG_MSG("KIOSK: Default target item '%s' not found; falling back to DEFAULT_DOSBOX.",
                cfg.default_target_uuid.c_str());
    } else if (cfg.default_boot_action == "LAST_PLAYED") {
        auto all_items = db.GetAllCatalogItems();
        const CatalogItemRecord* best_item = nullptr;
        for (const auto& item : all_items) {
            if (!item.last_launched_at.empty()) {
                if (!best_item || item.last_launched_at > best_item->last_launched_at) {
                    best_item = &item;
                }
            }
        }
        if (!best_item && !all_items.empty()) {
            best_item = &all_items[0];
        }
        if (best_item) {
            ctx.catalog_item_id = best_item->id;
            ctx.machine_id = best_item->machine_id;
            MachineRecord mach;
            if (db.GetMachine(best_item->machine_id, mach)) {
                ctx.is_real_hdd_boot = (mach.boot_mode == BootMode::REAL_HDD_BOOT);
            }
            return ctx;
        }

        auto machines = db.GetAllMachines();
        if (!machines.empty()) {
            ctx.machine_id = machines[0].id;
            ctx.is_real_hdd_boot = (machines[0].boot_mode == BootMode::REAL_HDD_BOOT);
            return ctx;
        }
    }

    // DEFAULT_DOSBOX fallback
    ctx.machine_id.clear();
    ctx.catalog_item_id.clear();
    ctx.is_real_hdd_boot = false;
    return ctx;
}

bool KioskManager::TriggerDefaultBootAction() {
    LaunchContext ctx = ResolveDefaultBootContext();
    if (!TryTransition(KioskState::STATE_SYNTHESIZE_LAUNCH)) return false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_launch_ctx = ctx;
    }
    LOG_MSG("KIOSK: Transitioned to STATE_SYNTHESIZE_LAUNCH (Machine: '%s', Item: '%s').",
            ctx.machine_id.c_str(), ctx.catalog_item_id.c_str());
    return true;
}

LaunchContext KioskManager::GetCurrentLaunchContext() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_launch_ctx;
}

void KioskManager::SetLaunchContext(const LaunchContext& ctx) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_launch_ctx = ctx;
}

bool KioskManager::RequestLaunchMachine(const std::string& machine_id, const std::string& custom_disk_path) {
    MachineRecord mach;
    if (!m_ctx.db.GetMachine(machine_id, mach)) {
        LOG_MSG("KIOSK: RequestLaunchMachine failed: Machine '%s' not found.", machine_id.c_str());
        return false;
    }

    LaunchContext ctx;
    ctx.machine_id = mach.id;
    ctx.catalog_item_id.clear();
    ctx.is_real_hdd_boot = (mach.boot_mode == BootMode::REAL_HDD_BOOT);
    ctx.custom_disk_path = custom_disk_path;

    // Only from the countdown or the shell: never while a launch or session is in flight
    if (!TryTransition(KioskState::STATE_SYNTHESIZE_LAUNCH)) return false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_launch_ctx = ctx;
    }
    return true;
}

bool KioskManager::RequestLaunchItem(const std::string& item_id) {
    CatalogItemRecord item;
    if (!m_ctx.db.GetItem(item_id, item)) {
        LOG_MSG("KIOSK: RequestLaunchItem failed: Item '%s' not found.", item_id.c_str());
        return false;
    }

    MachineRecord mach;
    bool has_mach = m_ctx.db.GetMachine(item.machine_id, mach);

    LaunchContext ctx;
    ctx.catalog_item_id = item.id;
    ctx.machine_id = item.machine_id;
    ctx.is_real_hdd_boot = has_mach && (mach.boot_mode == BootMode::REAL_HDD_BOOT);

    // Only from the countdown or the shell: never while a launch or session is in flight
    if (!TryTransition(KioskState::STATE_SYNTHESIZE_LAUNCH)) return false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_launch_ctx = ctx;
    }
    return true;
}

bool KioskManager::RequestDefaultDosboxLaunch() {
    LaunchContext ctx;
    ctx.machine_id.clear();
    ctx.catalog_item_id.clear();
    ctx.is_real_hdd_boot = false;
    // Only from the countdown or the shell: never while a launch or session is in flight
    if (!TryTransition(KioskState::STATE_SYNTHESIZE_LAUNCH)) return false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_launch_ctx = ctx;
    }
    return true;
}

bool KioskManager::SynthesizeAndPrepareLaunch(std::string& out_synthesized_conf) {
    // Releases the guest-session HDD pin on every failure path after it was taken
    struct GuestPinGuard {
        std::atomic<bool>& held;
        bool armed = false;
        explicit GuestPinGuard(std::atomic<bool>& h) : held(h) {}
        ~GuestPinGuard() {
            if (armed) {
                KioskFileSectorDevice::ReleaseGuestSessionPin();
                held.store(false);
            }
        }
    } guest_pin(m_holds_guest_pin);
    if (m_state.load() != KioskState::STATE_SYNTHESIZE_LAUNCH) {
        LOG_MSG("KIOSK: SynthesizeAndPrepareLaunch ignored: no launch was requested (state %s).",
                KioskStateName(m_state.load()));
        return false;
    }
    LaunchContext ctx;
    std::string base_conf;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        CleanupSessionArtifactsLocked();
        ctx = m_launch_ctx;
        base_conf = m_base_conf_path;
    }

    KioskDatabase& db = m_ctx.db;
    MachineRecord machine;
    if (!ctx.machine_id.empty()) {
        if (!db.GetMachine(ctx.machine_id, machine)) {
            LOG_MSG("KIOSK: SynthesizeAndPrepareLaunch: Machine '%s' not found, using default 386DX profile.",
                    ctx.machine_id.c_str());
            machine.id = "default";
            machine.display_name = "Default DOSBox-X Machine";
            machine.archetype_id = KioskArchetypes::DX_386;
            machine.archetype_tier = 3;
            machine.boot_mode = BootMode::INTEGRATED_DOS;
        }
    } else {
        machine.id = "default";
        machine.display_name = "Default DOSBox-X Machine";
        machine.archetype_id = KioskArchetypes::DX_386;
        machine.archetype_tier = 3;
        machine.boot_mode = BootMode::INTEGRATED_DOS;
    }

    CatalogItemRecord item;
    const CatalogItemRecord* item_ptr = nullptr;
    if (!ctx.catalog_item_id.empty()) {
        if (db.GetItem(ctx.catalog_item_id, item)) {
            item_ptr = &item;
        }
    }

    std::vector<CaddyBindingRecord> caddy;
    if (item_ptr) {
        caddy = db.GetCaddyBindingsForItem(item_ptr->id);
    }
    if (caddy.empty() && !ctx.machine_id.empty()) {
        caddy = db.GetCaddyBindingsForMachine(ctx.machine_id);
    }
    if (!ctx.custom_disk_path.empty()) {
        CaddyBindingRecord custom_floppy;
        custom_floppy.machine_id = machine.id;
        custom_floppy.target_drive = "A";
        custom_floppy.slot_order = 0;
        custom_floppy.resolved_file_path = ctx.custom_disk_path;
        custom_floppy.resolved_media_type = "FLOPPY_35_1440K";
        caddy.insert(caddy.begin(), custom_floppy);
    }

    // Phase 3 / Phase 5: Ephemeral Boot Injector or Pending OS Installer Boot for REAL_HDD_BOOT
    std::string active_dispatch_path;
    bool boot_installer_media = false;
    if (machine.boot_mode == BootMode::REAL_HDD_BOOT) {
        bool has_installer_media = false;
        for (size_t i = 0; i < caddy.size(); ++i) {
            if (caddy[i].target_drive == "A" || caddy[i].target_drive == "D") {
                has_installer_media = true;
                break;
            }
        }

        // If OS installation is still pending (!os_installed) and installer media is bound
        // for a Machine-Only launch on an existing HDD image, always boot the installer media
        // and bypass EnsureOneTimeAutoexecHook (covers blank, FDISK-partitioned, and formatted-
        // but-incomplete HDDs so interrupted installs can always resume).
        bool hdd_file_exists = false;
        if (!machine.primary_hdd_path.empty()) {
            hdd_file_exists = KioskHost::FileExists(machine.primary_hdd_path); // UTF-8 path
        }

        // Roll back any kiosk FAT write interrupted by a crash or power cut before DOSBox-X
        // mounts the image (the installer path below never opens it through the FAT layer).
        // Non-blocking: if an import is writing this image right now, refuse the launch.
        KioskFileSectorDevice::ReleaseGuestSessionPin(); // A previous launch in this process
        m_holds_guest_pin.store(false);
        // A software scan reads its image without excluding the guest pin, so never launch on an
        // image a queued or running scan targets, whichever machine requested it (no new scan
        // can be requested while this runs on the main thread)
        if (m_ctx.library.IsScanTargetingImage(machine.primary_hdd_path)) {
            LOG_MSG("KIOSK: SynthesizeAndPrepareLaunch refused: a software scan of '%s' is in progress.",
                    machine.primary_hdd_path.c_str());
            KioskNotices::PostNow("A software scan of this disk image is running. Try again when it finishes.", 4.0f);
            TryTransition(KioskState::STATE_SHELL_INTERACTIVE);
            return false;
        }
        if (hdd_file_exists &&
            !KioskFileSectorDevice::RecoverPendingJournal(machine.primary_hdd_path, nullptr, /*wait_for_lock=*/false)) {
            LOG_MSG("KIOSK: SynthesizeAndPrepareLaunch failed: '%s' is busy or an interrupted write could not be rolled back.",
                    machine.primary_hdd_path.c_str());
            KioskNotices::PostNow("Disk image is busy (an import may be running). Try again shortly.", 4.0f);
            TryTransition(KioskState::STATE_SHELL_INTERACTIVE);
            return false;
        }

        if (!machine.os_installed && item_ptr == nullptr && has_installer_media && hdd_file_exists) {
            boot_installer_media = true;
            LOG_MSG("KIOSK: Pending OS installation (!os_installed) with bound installer media; booting installer without AUTOEXEC hook.");
        } else if (!hdd_file_exists ||
                   // Only a title launch needs the AUTOEXEC dispatch hook: a machine-only boot
                   // leaves the guest disk as the user made it (part 24, §9.2)
                   (item_ptr != nullptr && !m_ctx.boot_injector.EnsureOneTimeAutoexecHook(machine.primary_hdd_path))) {
            LOG_MSG("KIOSK: SynthesizeAndPrepareLaunch failed: Unable to prepare primary HDD image '%s'.",
                    machine.primary_hdd_path.c_str());
            TryTransition(KioskState::STATE_SHELL_INTERACTIVE);
            return false;
        } else {
            std::string dispatch_path = KioskHost::GetSessionDispatchImagePath();
            for (const auto& b : caddy) {
                if (b.target_drive == "B") {
                    LOG_MSG("KIOSK: Drive B: is reserved for ephemeral dispatch floppy during REAL_HDD_BOOT; redirecting B: caddy media '%s' to Drive A: swap queue.",
                            b.resolved_file_path.c_str());
                }
            }
            if (item_ptr != nullptr) {
                // Mode A: Carousel Game/App Launch -> KIOSKGO.BAT + KIOSKEXT.COM
                if (!m_ctx.boot_injector.BuildDispatchVolume(dispatch_path, machine, *item_ptr)) {
                    LOG_MSG("KIOSK: SynthesizeAndPrepareLaunch failed: Unable to build dispatch volume '%s'.",
                            dispatch_path.c_str());
                    TryTransition(KioskState::STATE_SHELL_INTERACTIVE);
                    return false;
                }
                active_dispatch_path = dispatch_path;
            } else {
                // Mode B: Machine-Only Boot -> Idle floppy (KIOSKEXT.COM only, no KIOSKGO.BAT)
                if (!m_ctx.boot_injector.BuildIdleDispatchVolume(dispatch_path)) {
                    LOG_MSG("KIOSK: SynthesizeAndPrepareLaunch failed: Unable to build idle dispatch volume '%s'.",
                            dispatch_path.c_str());
                    TryTransition(KioskState::STATE_SHELL_INTERACTIVE);
                    return false;
                }
                active_dispatch_path = dispatch_path;
            }
        }

        // Keep kiosk writers (e.g. a background Mode B import) off this image while the guest
        // has it mounted; the pin lasts until teardown / re-exec.
        if (hdd_file_exists && KioskFileSectorDevice::PinForGuestSession(machine.primary_hdd_path)) {
            guest_pin.armed = true; // Released by the guard on any failure below
            m_holds_guest_pin.store(true);
        } else if (hdd_file_exists) {
            LOG_MSG("KIOSK: SynthesizeAndPrepareLaunch failed: '%s' is being written or has an interrupted write pending.",
                    machine.primary_hdd_path.c_str());
            KioskNotices::PostNow("Disk image is busy (an import may be running). Try again shortly.", 4.0f);
            if (!active_dispatch_path.empty()) {
                m_ctx.boot_injector.CleanupDispatchVolume(active_dispatch_path);
            }
            TryTransition(KioskState::STATE_SHELL_INTERACTIVE);
            return false;
        }
    }

    AutoexecInputs launch_inputs = BuildAutoexecInputs(caddy);
    launch_inputs.dispatch_image_path = active_dispatch_path;
    launch_inputs.boot_installer_media = boot_installer_media;
    out_synthesized_conf = ConfigSynthesizer::GetInstance().SynthesizeConfig(
        machine, item_ptr, caddy, launch_inputs, base_conf
    );

    std::string session_conf_path;
    if (!ctx.machine_id.empty() || !ctx.catalog_item_id.empty() || !base_conf.empty()) {
        std::string candidate_conf = KioskHost::GetSessionConfPath();
        if (!ConfigSynthesizer::GetInstance().WriteConfigFile(out_synthesized_conf, candidate_conf)) {
            LOG_MSG("KIOSK: SynthesizeAndPrepareLaunch failed: Unable to write session configuration to '%s'.",
                    candidate_conf.c_str());
            if (!active_dispatch_path.empty()) {
                m_ctx.boot_injector.CleanupDispatchVolume(active_dispatch_path);
            }
            KioskHost::RemoveSessionRuntimeDirIfEmpty();
            TryTransition(KioskState::STATE_SHELL_INTERACTIVE);
            return false;
        }
        session_conf_path = candidate_conf;
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_last_synthesized_conf = out_synthesized_conf;
        m_active_dispatch_image_path = active_dispatch_path;
        m_session_conf_path = session_conf_path;
        // Counted once DOSBox-X has loaded the session config (OnSessionConfigLoaded)
        m_pending_play_item_id = (item_ptr != nullptr) ? item_ptr->id : std::string();
    }

    guest_pin.armed = false; // Launch succeeded: the pin stays until session teardown
    TryTransitionFrom(KioskState::STATE_SYNTHESIZE_LAUNCH, KioskState::STATE_EMULATION_RUNNING);
    LOG_MSG("KIOSK: Configuration synthesized (%u bytes); entering STATE_EMULATION_RUNNING.",
            static_cast<unsigned int>(out_synthesized_conf.size()));
    return true;
}

std::string KioskManager::GetLastSynthesizedConfig() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_last_synthesized_conf;
}

std::string KioskManager::GetActiveDispatchImagePath() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_active_dispatch_image_path;
}

std::string KioskManager::GetSessionConfPath() const {
    std::string path;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        path = m_session_conf_path;
    }
    // DOSBox-X parses this file itself, so hand it a path its file code can open (a file
    // system call on a non-ASCII path: made outside the lock)
    return KioskHost::GetEmulatorPath(path);
}

void KioskManager::OnSessionConfigLoaded(bool loaded) {
    std::string item_id;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        item_id.swap(m_pending_play_item_id); // Once per launch, loaded or not
    }
    if (item_id.empty()) return;
    if (!loaded) {
        LOG_MSG("KIOSK: DOSBox-X could not load the session config; '%s' is not counted as played.",
                item_id.c_str());
        return;
    }
    if (m_ctx.db.IsOpen()) {
        m_ctx.db.IncrementPlayCount(item_id);
    }
}

AutoexecInputs KioskManager::BuildAutoexecInputs(const std::vector<CaddyBindingRecord>& caddy) const {
    AutoexecInputs inputs;
    inputs.usb_containment_checked = true;
    KioskDatabase& db = m_ctx.db;
    const KioskUsbBridge& usb = m_ctx.usb;
    for (size_t i = 0; i < caddy.size(); ++i) {
        const CaddyBindingRecord& b = caddy[i];
        if (b.media_id.empty()) continue;
        MediaPoolRecord mrec;
        if (!db.IsOpen() || !db.GetMedia(b.media_id, mrec)) {
            // Fail closed: the row may have been purged (e.g. a USB volume removal) after the
            // caddy list was copied, so its USB classification is unknown
            LOG_MSG("KIOSK: Rejecting media for drive %s: media record could not be resolved", b.target_drive.c_str());
            inputs.escaped_usb_media_ids.insert(b.media_id);
        } else if (mrec.is_removable_usb &&
                   !usb.IsPathContainedInActiveRemovableMount(b.resolved_file_path)) {
            inputs.escaped_usb_media_ids.insert(b.media_id);
        }
    }
    // The D: image an installer boot uses is the mounted one with the lowest slot_order (the
    // synthesizer's order, after dropping rejected USB media). Floppy-emulation El Torito discs
    // (Windows 95/98) boot through A:; the synthesizer cannot read files itself.
    const CaddyBindingRecord* boot_cd = nullptr;
    for (size_t i = 0; i < caddy.size(); ++i) {
        const CaddyBindingRecord& b = caddy[i];
        if (b.target_drive != "D" || b.resolved_file_path.empty()) continue;
        if (!b.media_id.empty() && inputs.escaped_usb_media_ids.count(b.media_id) != 0) continue;
        if (boot_cd == nullptr || b.slot_order < boot_cd->slot_order) boot_cd = &b;
    }
    int media_type = -1;
    if (boot_cd != nullptr && MediaInspector::ReadElToritoBootMediaType(boot_cd->resolved_file_path, media_type)) {
        inputs.cd_boot_floppy_emulation = (media_type >= 1 && media_type <= 3);
    }
    inputs.auto_mount_usb_docs = GetConfig().auto_mount_usb_docs;
    if (inputs.auto_mount_usb_docs) {
        inputs.usb_documents_dir = usb.GetPreferredUsbDocumentsDir();
    }
    return inputs;
}

void KioskManager::EnterRuntimeOverlay() {
    if (!TryTransitionFrom(KioskState::STATE_EMULATION_RUNNING, KioskState::STATE_RUNTIME_OVERLAY)) {
        return;
    }
    LOG_MSG("KIOSK: Entering STATE_RUNTIME_OVERLAY (Emulation paused).");
    if (m_frontend != nullptr) {
        m_frontend->OnEnterRuntimeOverlay();
    }
}

void KioskManager::ResumeEmulation() {
    if (!TryTransitionFrom(KioskState::STATE_RUNTIME_OVERLAY, KioskState::STATE_EMULATION_RUNNING)) {
        return;
    }
    LOG_MSG("KIOSK: Resuming STATE_EMULATION_RUNNING.");
}

void KioskManager::AbortSessionToShell() {
    KioskState cur = m_state.load();
    if (cur != KioskState::STATE_RUNTIME_OVERLAY && cur != KioskState::STATE_EMULATION_RUNNING) {
        return;
    }
    LOG_MSG("KIOSK: User aborted active session to return to Kiosk Shell.");
    OnGuestShutdown(KioskShutdownReason::USER_OVERLAY_ABORT);
}

namespace {
// Whether the image's first FAT volume has a DOS/Windows system file in its root (MS-DOS and
// Windows 9x IO.SYS, FreeDOS KERNEL.SYS, PC DOS IBMBIO.COM). Read-only. While a session runs,
// DOSBox-X holds the mounted image without sharing (Windows lockmount) and may still buffer the
// guest's writes, so a mounted image is read through the emulator's own disk; otherwise the file.
bool HddHoldsInstalledOs(const std::string& hdd_path) {
    if (hdd_path.empty()) return false;
    KioskFatVolume volume;
    std::string err;
    imageDisk* mounted = KioskMediaBridge::FindMountedHardDisk(KioskHost::GetEmulatorPath(hdd_path));
    const bool opened = (mounted != NULL)
                            ? volume.OpenImageDisk(mounted, &err)
                            : volume.OpenImageFile(hdd_path, /*writable=*/false, &err);
    if (!opened) {
        LOG_MSG("KIOSK: Could not read '%s' to look for an installed OS: %s", hdd_path.c_str(), err.c_str());
        return false;
    }
    static const char* const kSystemFiles[] = { "\\IO.SYS", "\\KERNEL.SYS", "\\IBMBIO.COM" };
    for (const char* name : kSystemFiles) {
        FatDirEntry entry;
        if (volume.FindPath(name, entry) && !entry.is_directory) return true;
    }
    return false;
}
} // anonymous namespace

bool KioskManager::BuildInSessionRebootAutoexec(
    std::string& out_autoexec_body,
    const std::string& live_drive_a,
    const std::string& live_drive_b,
    const std::string& live_drive_d,
    const std::string& live_drive_e
) {
    out_autoexec_body.clear();
    LaunchContext ctx;
    std::string dispatch_path;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        ctx = m_launch_ctx;
        dispatch_path = m_active_dispatch_image_path;
    }

    if (!ctx.is_real_hdd_boot || ctx.machine_id.empty()) {
        return false;
    }

    MachineRecord machine;
    if (!m_ctx.db.IsOpen() ||
        !m_ctx.db.GetMachine(ctx.machine_id, machine)) {
        return false;
    }

    std::vector<CaddyBindingRecord> live_caddy;
    // DriveManager reports paths in the form they were mounted with (KioskHost::GetEmulatorPath)
    const std::string dispatch_emu_path = KioskHost::GetEmulatorPath(dispatch_path);
    auto push_live = [&](const char* drv, const std::string& path) {
        if (path.empty()) return;
        if (std::string(drv) == "B" && !dispatch_path.empty() && path == dispatch_emu_path) return;
        CaddyBindingRecord b;
        b.machine_id = machine.id;
        b.target_drive = drv;
        b.slot_order = 1;
        b.resolved_file_path = path;
        live_caddy.push_back(b);
    };
    push_live("A", live_drive_a);
    push_live("B", live_drive_b);
    push_live("D", live_drive_d);
    push_live("E", live_drive_e);

    // Mirror real PC BIOS boot order:
    // - If a floppy is still inserted in Drive A:, boot from A: (e.g. mid-install FDISK reboot).
    // - If Drive A: is ejected and OS is not yet marked installed but CD D: is present, boot D:.
    // - Otherwise (all installer media ejected), boot from primary HDD C:.
    // - A CD left in D: stops forcing the installer once the hard disk holds an installed OS:
    //   a floppy-emulation boot CD (Windows 95/98) puts its boot image in A: where the media
    //   bridge does not see it and the user cannot eject it, so Setup's final restart would
    //   otherwise boot the CD and start Setup over.
    const bool hdd_has_os = !machine.os_installed && HddHoldsInstalledOs(machine.primary_hdd_path);
    const bool boot_installer = !live_drive_a.empty() ||
                                (!machine.os_installed && !live_drive_d.empty() && !hdd_has_os);

    // No journal recovery needed here: the guest-session pin taken at launch has kept every
    // kiosk FAT writer off this HDD since it was mounted, so no kiosk write can be pending.

    if (!boot_installer && !machine.os_installed && !machine.primary_hdd_path.empty()) {
        // An OS found on the disk counts; otherwise a bootable MBR. The file read fails while
        // DOSBox-X holds the mounted image without sharing (Windows lockmount), which the
        // disk read in HddHoldsInstalledOs does not.
        bool bootable = hdd_has_os;
        if (!bootable) {
            std::FILE* hdd = KioskHost::OpenFile(machine.primary_hdd_path, "rb"); // UTF-8 path
            if (hdd != nullptr) {
                unsigned char mbr[512] = {0};
                const size_t got = std::fread(mbr, 1, sizeof(mbr), hdd);
                std::fclose(hdd);
                bootable = (got == 512 && mbr[510] == 0x55 && mbr[511] == 0xAA);
            }
        }
        if (bootable) {
            machine.os_installed = true;
            if (m_ctx.db.UpdateMachine(machine)) {
                LOG_MSG("KIOSK: Detected an installed OS on '%s' after installer media ejection; marked '%s' as os_installed=true.",
                        machine.primary_hdd_path.c_str(), machine.display_name.c_str());
            }
        }
    }

    // A session that began as an installer boot has no dispatch floppy. Booting C: brings the
    // idle one (KIOSKEXT.COM only): with B: empty, a hooked AUTOEXEC.BAT's IF EXIST B:\...
    // stopped the boot at "General failure reading drive B".
    if (!boot_installer && dispatch_path.empty()) {
        const std::string idle_path = KioskHost::GetSessionDispatchImagePath();
        if (m_ctx.boot_injector.BuildIdleDispatchVolume(idle_path)) {
            dispatch_path = idle_path;
            std::lock_guard<std::mutex> lock(m_mutex);
            m_active_dispatch_image_path = idle_path;
        } else {
            LOG_MSG("KIOSK: Could not build the idle dispatch floppy for the reboot; B: stays empty.");
        }
    }

    AutoexecInputs reboot_inputs = BuildAutoexecInputs(live_caddy);
    reboot_inputs.dispatch_image_path = dispatch_path;
    reboot_inputs.boot_installer_media = boot_installer;
    std::string full_autoexec = ConfigSynthesizer::GetInstance().SynthesizeAutoexec(
        machine, nullptr, live_caddy, reboot_inputs
    );
    const std::string header = "[autoexec]\n";
    const std::string body = (full_autoexec.compare(0, header.size(), header) == 0)
                                 ? full_autoexec.substr(header.size())
                                 : full_autoexec;
    // The body goes straight to the shell, not through the config parser (Config::ParseConfigFile),
    // so drop what that parser skips: blank lines and lines whose first non-blank character is
    // '#'. The shell would run a comment as a command ('Bad command or filename - "#"').
    size_t pos = 0;
    while (pos < body.size()) {
        size_t end = body.find('\n', pos);
        if (end == std::string::npos) end = body.size();
        const std::string line = body.substr(pos, end - pos);
        const size_t first = line.find_first_not_of(" \t\r");
        if (first != std::string::npos && line[first] != '#') {
            out_autoexec_body += line;
            out_autoexec_body += '\n';
        }
        pos = end + 1;
    }
    return true;
}

void KioskManager::OnGuestShutdown(KioskShutdownReason reason) {
    // Only a running (or overlay-paused) session can end. A second notification for the same
    // session (overlay abort, then the unwinding catch handler) finds the shell state and is a
    // no-op, as is a shutdown after appliance exit (DISABLED).
    if (!TryTransitionFrom(KioskState::STATE_EMULATION_RUNNING, KioskState::STATE_SHELL_INTERACTIVE) &&
        !TryTransitionFrom(KioskState::STATE_RUNTIME_OVERLAY, KioskState::STATE_SHELL_INTERACTIVE)) {
        return;
    }
    LOG_MSG("KIOSK: Guest session ended (Reason: %s). Returning to STATE_SHELL_INTERACTIVE.",
            KioskShutdownReasonToString(reason));
    m_last_shutdown_reason.store(reason);
    m_completed_sessions.fetch_add(1);
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        CleanupSessionArtifactsLocked();
        m_launch_ctx = LaunchContext();
    }
    if (m_frontend != nullptr) {
        m_frontend->OnCatalogChanged(); // Play counts / os_installed may have changed
    }
}

bool KioskManager::RelaunchIntoInteractiveShell(
    const char* argv0,
    const std::string& db_path,
    const std::string& conf_path
) {
#if defined(_WIN32)
    (void)argv0;
    wchar_t module_path[MAX_PATH];
    DWORD len = GetModuleFileNameW(NULL, module_path, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) {
        return false;
    }

    std::wstring cmdline = L"\"";
    cmdline += module_path;
    cmdline += L"\" -kiosk-mode -kiosk-skip-countdown";

    auto append_utf8_arg = [&](const wchar_t* flag, const std::string& val) {
        if (val.empty()) return;
        int wlen = MultiByteToWideChar(CP_UTF8, 0, val.c_str(), -1, NULL, 0);
        if (wlen > 1) {
            std::vector<wchar_t> wbuf(static_cast<size_t>(wlen), 0);
            MultiByteToWideChar(CP_UTF8, 0, val.c_str(), -1, wbuf.data(), wlen);
            cmdline += L" ";
            cmdline += flag;
            cmdline += L" \"";
            cmdline += wbuf.data();
            cmdline += L"\"";
        }
    };

    append_utf8_arg(L"-kiosk-db", db_path);
    append_utf8_arg(L"-kiosk-conf", conf_path);

    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    ZeroMemory(&pi, sizeof(pi));

    std::vector<wchar_t> mutable_cmd(cmdline.begin(), cmdline.end());
    mutable_cmd.push_back(L'\0');

    if (!CreateProcessW(module_path, mutable_cmd.data(), NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
        return false;
    }
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return true;
#else
    std::string resolved_exe;
    char self_buf[4096];
    ssize_t self_len = ::readlink("/proc/self/exe", self_buf, sizeof(self_buf) - 1);
    if (self_len > 0) {
        self_buf[self_len] = '\0';
        resolved_exe.assign(self_buf, static_cast<size_t>(self_len));
    } else if (argv0 && *argv0) {
        resolved_exe = argv0;
    } else {
        return false;
    }

    std::vector<std::string> arg_strings;
    arg_strings.push_back(resolved_exe);
    arg_strings.push_back("-kiosk-mode");
    arg_strings.push_back("-kiosk-skip-countdown");
    if (!db_path.empty()) {
        arg_strings.push_back("-kiosk-db");
        arg_strings.push_back(db_path);
    }
    if (!conf_path.empty()) {
        arg_strings.push_back("-kiosk-conf");
        arg_strings.push_back(conf_path);
    }

    std::vector<char*> argv_ptrs;
    for (size_t i = 0; i < arg_strings.size(); ++i) {
        argv_ptrs.push_back(const_cast<char*>(arg_strings[i].c_str()));
    }
    argv_ptrs.push_back(nullptr);

    execv(resolved_exe.c_str(), argv_ptrs.data());
    if (argv0 && *argv0) {
        execvp(argv0, argv_ptrs.data());
    }
    return false;
#endif
}

void KioskManager::RequestApplianceExit() {
    LOG_MSG("KIOSK: Appliance exit requested.");
    m_exit_requested.store(true);
    TryTransition(KioskState::DISABLED);
}

#endif // defined(C_KIOSK)
