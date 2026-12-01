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

class KioskManager {
public:
    static KioskManager& GetInstance();

    // Installs the presentation layer (see kiosk_frontend.h); nullptr runs headless. Call on
    // the main thread before Initialize(). The frontend must outlive the next Shutdown().
    void SetFrontend(KioskFrontend* frontend) { m_frontend = frontend; }
    KioskFrontend* GetFrontend() const { return m_frontend; }

    // The core subsystems (see kiosk_context.h). Valid for the whole process lifetime.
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
    void SetKioskModeActive(bool active) { m_kiosk_active.store(active); }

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
    std::string GetSessionConfPath() const;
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
    KioskManager();
    ~KioskManager();
    KioskManager(const KioskManager&) = delete;
    KioskManager& operator=(const KioskManager&) = delete;

    // Atomically moves to `to` if the current state allows it; logs and returns false otherwise.
    bool TryTransition(KioskState to);
    // Atomically moves from exactly `from` to `to` (compare-and-swap); false if the state differs.
    bool TryTransitionFrom(KioskState from, KioskState to);

    void CleanupSessionArtifactsLocked();
    void UpdateParsedOverlayHotkeyLocked();

    // The process-wide core's context. First member: binding it constructs KioskCore before
    // KioskManager finishes constructing, so the core outlives the ~KioskManager() -> Shutdown()
    // that uses it.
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
    float m_watchdog_timer = 30.0f;
    bool m_initialized = false;
    std::atomic<bool> m_kiosk_active;
    std::atomic<bool> m_skip_countdown;
    std::atomic<bool> m_exit_requested;
    std::atomic<KioskShutdownReason> m_last_shutdown_reason;
    std::atomic<int> m_completed_sessions;
};

#endif // DOSBOX_KIOSK_MAIN_H
