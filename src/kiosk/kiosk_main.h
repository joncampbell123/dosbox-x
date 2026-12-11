#ifndef DOSBOX_KIOSK_MAIN_H
#define DOSBOX_KIOSK_MAIN_H

#include "kiosk_types.h"
#include "kiosk_context.h"
#include <string>
#include <memory>
#include <atomic>
#include <mutex>

typedef union SDL_Event SDL_Event;
struct AutoexecInputs;
class KioskFrontend;

// Registers Z:\SYSTEM\KIOSKLCK.COM in kiosk mode only; returns whether it did. Called from
// upstream's Add_VFiles (dos_programs.cpp declares it locally there, to keep kiosk headers out).
bool Kiosk_RegisterDosPrograms(void);

// In-session reboots of a real-HDD session. A reset rebuilds [autoexec] from the drives as
// they are now (an ejected installer floppy stays out, the HDD boots once A: is empty), so a
// guest boots what a real PC would. sdlmain's reboot_machine branch calls
// Kiosk_PrepareInSessionReboot directly; a guest's own reset (JMP F000:FFF0, Ctrl+Alt+Del
// under MS-DOS) runs through the BIOS POST into a new DOS kernel boot instead, so
// Kiosk_InstallRebootHooks registers VM events: a guest OS boot arms the rebuild and the next
// DOS kernel boot performs it (Kiosk_OnDosKernelBoot returns whether it did). Main thread.
void Kiosk_InstallRebootHooks(void);
void Kiosk_NoteGuestOsBoot(void);
bool Kiosk_OnDosKernelBoot(void);
// Rebuilds [autoexec] for the reboot and, when the guest had shut the DOS kernel down, frees
// the shelved images of ejected floppies. Disarms the pending kernel-boot rebuild.
void Kiosk_PrepareInSessionReboot(bool guest_kernel_was_disabled);

class KioskManager {
public:
    // The process-wide manager, on KioskCore::Get(). Host glue (sdlmain, BIOS traps, output)
    // talks to this one.
    static KioskManager& GetInstance();
    // A manager on another core (tests, tools); ctx must outlive it. Only the process-wide manager
    // may call Initialize() and run sessions: systemd notifications, live USB polling, the session
    // runtime directory and files, the guest-session HDD pin, DOSBox-X's globals and
    // RelaunchIntoInteractiveShell() are process-wide. A second manager serves config and default
    // boot resolution on its own core; it stays DISABLED, so it refuses launch requests (those
    // need an initialized manager). A UI attached to it (KioskUI::InitializeContext) must be
    // moved or shut down before it is destroyed.
    explicit KioskManager(const KioskContext& ctx);
    ~KioskManager();
    KioskManager(const KioskManager&) = delete;
    KioskManager& operator=(const KioskManager&) = delete;

    // Installs the presentation layer (see kiosk_frontend.h); nullptr runs headless. Call on
    // the main thread before Initialize(). The frontend must outlive the next Shutdown().
    void SetFrontend(KioskFrontend* frontend) { m_frontend = frontend; }
    KioskFrontend* GetFrontend() const { return m_frontend; }

    // The core subsystems (see kiosk_context.h) this manager was built on
    const KioskContext& GetContext() const { return m_ctx; }

    bool Initialize(const std::string& db_path, const std::string& base_conf);
    void RunMainLoop();
    void Shutdown();

    // Lifecycle state. Read-only from outside: transitions happen only through the intent
    // methods below (RequestLaunch*, CancelWatchdog, EnterRuntimeOverlay, OnGuestShutdown, ...),
    // each validated against IsLegalTransition().
    KioskState GetState() const { return m_state.load(); }
    static bool IsLegalTransition(KioskState from, KioskState to);

    bool IsKioskModeActive() const { return m_kiosk_active.load(); }
    void SetKioskModeActive(bool active) {
        m_kiosk_active.store(active);
        // The gate upstream files read (kiosk_types.h) is process-wide: only the process-wide
        // manager drives it, so tearing down another manager never turns it off mid-session
        if (this == &GetInstance()) Kiosk_SetModeActive(active);
    }

    bool IsSkipCountdown() const { return m_skip_countdown.load(); }
    void SetSkipCountdown(bool skip) { m_skip_countdown.store(skip); }

    // Configuration & Watchdog
    KioskConfigRecord GetConfig() const;
    bool ReloadConfig();
    float GetWatchdogRemainingSec() const;
    void SetWatchdogRemainingSec(float sec);
    void UpdateWatchdog(float delta_sec);
    void CancelWatchdog();

    // Input & Pre-Boot Routing
    bool HandlePreBootInputEvent(const SDL_Event& event);
    static bool IsIntentionalUserInput(const SDL_Event& event);
    bool IsOverlayHotkeyEvent(const SDL_Event& event, const uint8_t* kb_state) const;

    // Default Boot Target Resolution & Launch Requests
    LaunchContext ResolveDefaultBootContext() const;
    bool TriggerDefaultBootAction();

    LaunchContext GetCurrentLaunchContext() const;
    void SetLaunchContext(const LaunchContext& ctx);

    bool RequestLaunchMachine(const std::string& machine_id, const std::string& custom_disk_path = "");
    bool RequestLaunchItem(const std::string& item_id);
    bool RequestDefaultDosboxLaunch();

    // Launch Synthesis & Session Execution
    bool SynthesizeAndPrepareLaunch(std::string& out_synthesized_conf);
    std::string GetLastSynthesizedConfig() const;
    std::string GetActiveDispatchImagePath() const;
    std::string GetSessionConfPath() const; // In the form DOSBox-X opens (KioskHost::GetEmulatorPath)
    // DOSBox-X has tried to load the session .conf (the last step before the machine starts).
    // A catalog item's play count goes up here, once per launch, and only when it loaded: a
    // launch whose config DOSBox-X could not read never ran the item.
    void OnSessionConfigLoaded(bool loaded);
    // Gathers the host facts ConfigSynthesizer needs (USB containment per caddy binding,
    // USB DOCUMENTS auto-mount) so the synthesizer itself stays free of global lookups.
    AutoexecInputs BuildAutoexecInputs(const std::vector<CaddyBindingRecord>& caddy) const;

    // Runtime Overlay & Guest Return Lifecycle
    void EnterRuntimeOverlay();
    void ResumeEmulation();
    void AbortSessionToShell();
    void OnGuestShutdown(KioskShutdownReason reason);

    // Re-synthesizes [autoexec] body for an in-session guest reboot (Ctrl+Alt+Del / INT 19h)
    // using live non-ejected drive paths so ejected installer media is not re-mounted/re-booted.
    bool BuildInSessionRebootAutoexec(
        std::string& out_autoexec_body,
        const std::string& live_drive_a,
        const std::string& live_drive_b,
        const std::string& live_drive_d,
        const std::string& live_drive_e
    );

    static bool RelaunchIntoInteractiveShell(
        const char* argv0,
        const std::string& db_path = "",
        const std::string& conf_path = ""
    );

    void RequestApplianceExit();
    bool IsExitRequested() const { return m_exit_requested.load(); }

    KioskShutdownReason GetLastShutdownReason() const { return m_last_shutdown_reason.load(); }
    int GetCompletedSessionCount() const { return m_completed_sessions.load(); }

private:
    // Atomically moves to `to` if the current state allows it; logs and returns false otherwise.
    bool TryTransition(KioskState to);
    // Atomically moves from exactly `from` to `to` (compare-and-swap); false if the state differs.
    bool TryTransitionFrom(KioskState from, KioskState to);

    // Removes this manager's dispatch volume and session .conf; then the shared session runtime
    // directory if empty, when it had artifacts or remove_runtime_dir is set
    void CleanupSessionArtifactsLocked(bool remove_runtime_dir = true);
    void UpdateParsedOverlayHotkeyLocked();

    // The core's context. For GetInstance() the argument constructs KioskCore before the
    // manager, so the core outlives the ~KioskManager() -> Shutdown() that uses it.
    const KioskContext& m_ctx;
    KioskFrontend* m_frontend = nullptr; // Main thread only
    mutable std::mutex m_mutex;
    std::atomic<KioskState> m_state;
    KioskConfigRecord m_config;
    std::atomic<int> m_overlay_mod_scancode;
    std::atomic<int> m_overlay_key_sym;
    mutable std::atomic<bool> m_overlay_chord_latched;
    LaunchContext m_launch_ctx;
    std::string m_base_conf_path;
    std::string m_last_synthesized_conf;
    std::string m_active_dispatch_image_path;
    std::string m_session_conf_path;
    std::string m_pending_play_item_id; // Counted by OnSessionConfigLoaded
    float m_watchdog_timer = 30.0f;
    bool m_initialized = false;
    std::atomic<bool> m_kiosk_active;
    std::atomic<bool> m_skip_countdown;
    std::atomic<bool> m_exit_requested;
    std::atomic<KioskShutdownReason> m_last_shutdown_reason;
    std::atomic<int> m_completed_sessions;
    // This manager took the process-wide guest-session HDD pin (SynthesizeAndPrepareLaunch) and
    // has not released it; Shutdown() releases only a pin it holds
    std::atomic<bool> m_holds_guest_pin{false};
};

#endif // DOSBOX_KIOSK_MAIN_H
