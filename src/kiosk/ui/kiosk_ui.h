#ifndef DOSBOX_KIOSK_UI_H
#define DOSBOX_KIOSK_UI_H

#include "../kiosk_types.h"
#include "../kiosk_context.h"
#include "view_carousel.h"
#include "imgui.h"
#include <atomic>
#include <deque>
#include <functional>
#include <string>
#include <utility>
#include <vector>

struct SDL_Window;
class KioskFrontend;
class KioskManager;
typedef union SDL_Event SDL_Event;

struct KioskThemePalette {
    std::string name;
    ImVec4 accent;
    ImVec4 accent_dim;
    ImVec4 bg_dark;
    ImVec4 card_bg;
    ImVec4 card_border;
    ImVec4 text_primary;
    ImVec4 text_muted;
};

class KioskUI {
public:
    static KioskUI& GetInstance();
    // This UI as the core's presentation port (KioskManager::SetFrontend)
    static KioskFrontend& GetFrontend();

    bool Initialize(SDL_Window* window = nullptr, void* gl_context = nullptr);
    // Headless setup. The UI serves manager (launches, config, lifecycle) and reaches the core
    // subsystems through manager's context. manager must stay alive until the UI is attached to
    // another one or Shutdown() runs. The no-argument form keeps the manager already attached, or
    // attaches KioskManager::GetInstance(). The host glue (sdlmain: exit and resume polling, the
    // overlay hotkey) and KioskNotices still talk to the process-wide manager only.
    bool InitializeContext(KioskManager& manager);
    bool InitializeContext();
    // The manager given to InitializeContext(), or KioskManager::GetInstance() before that
    KioskManager& GetManager() const;
    // GetManager().GetContext(): the core subsystems
    const KioskContext& GetCoreContext() const;
    // GetInstance().GetManager() / GetCoreContext(): how the views (carousel, wizard, watchdog,
    // runtime overlay) reach the manager, database, library service and USB bridge. Main thread only.
    static KioskManager& Manager();
    static const KioskContext& Core();
    // Writes cfg to the manager's core and has the manager reload it. False when the write fails.
    bool SaveConfig(const KioskConfigRecord& cfg);
    bool InitializeBackend(SDL_Window* window, void* gl_context);
    void ShutdownBackend();
    void Shutdown();

    bool IsInitialized() const { return m_context_initialized; }
    bool IsBackendInitialized() const { return m_backend_initialized; }

    bool ProcessEvent(const SDL_Event* event);
    void NewFrame();
    void RenderFrame();

    // Active state rendering & compositing
    void RenderCrtBackdrop();
    void RenderCountdownBanner(float remaining_sec);
    void RenderInteractiveShell();
    void RenderInteractiveShellPlaceholder(); // Backwards-compatible alias -> RenderInteractiveShell()
    void RenderRuntimeOverlayPlaceholder();
    void CompositeActiveState();
    void UpdateImGuiNavFlagsForState(KioskState state);

    // Theme & Visual Styling
    void ApplyTheme(const std::string& theme_name);
    const KioskThemePalette& GetThemePalette() const { return m_theme; }

    // Hub Navigation & Toast Feedback
    KioskHubTab GetActiveTab() const { return m_active_tab; }
    void SetActiveTab(KioskHubTab tab);
    void ShowToast(const std::string& message, float duration_sec = 3.0f); // Replaces the current toast
    // Shows message after the current toast instead of replacing it (background-job outcomes,
    // which must not be lost). Up to kMaxQueuedToasts wait; beyond that the oldest without a
    // claim is dropped (this one, if all older ones have claims). False when this one was
    // dropped: a repeat of a toast already showing or waiting, or the overflow. claim runs
    // once, as the toast is first drawn (RenderToastOverlay); false drops it unseen. A toast
    // replaced or dropped before it is drawn never runs its claim.
    bool QueueToast(const std::string& message, float duration_sec = 3.0f,
                    std::function<bool()> claim = std::function<bool()>());
    // Shows message now; the toast it replaces resumes after it with the time it had left
    void InterruptToast(const std::string& message, float duration_sec = 3.0f);
    // Advances the toast timer; when the current toast expires the next queued one shows
    void TickToasts(float delta_sec);
    std::string GetActiveToastMessage() const { return (m_toast_timer > 0.0f) ? m_toast_message : ""; }

    // Zero-per-frame-SQLite catalog cache
    void InvalidateCatalogCache();
    void InvalidateSettingsDraft();
    void EnsureCatalogCacheLoaded();
    const KioskConfigRecord& GetCachedConfig() const { return m_cached_config; }
    const std::vector<CatalogItemRecord>& GetCachedItems() const { return m_cached_items; }
    const std::vector<MachineRecord>& GetCachedMachines() const { return m_cached_machines; }
    const std::vector<OSDistributionRecord>& GetCachedOSDistributions() const { return m_cached_os_dists; }
    const std::vector<MediaPoolRecord>& GetCachedMedia() const { return m_cached_media; }

    std::string GetImGuiVersion() const;

private:
    KioskUI();
    ~KioskUI();
    KioskUI(const KioskUI&) = delete;
    KioskUI& operator=(const KioskUI&) = delete;

    void ProcessPendingInputActions();
    void RenderSettingsTab();
    void RenderToastOverlay(float delta_sec);
    void ShowToastInternal(const std::string& message, float duration_sec, // Keeps a held toast
                           std::function<bool()> claim = std::function<bool()>());
    void ClaimActiveToast(); // Runs the active toast's claim as it is first drawn
    float AdvanceFrameClock(); // Seconds since the last shell or countdown frame (toast timing)

    KioskManager* m_manager = nullptr;       // Set by InitializeContext(); not owned
    bool m_context_initialized = false;
    bool m_backend_initialized = false;
    std::atomic<uint64_t> m_cache_generation{1};
    uint64_t m_loaded_generation = 0;        // m_cache_generation + DB change generation at load
    uint64_t m_loaded_config_generation = 0; // DB config generation the settings draft was taken from
    SDL_Window* m_window = nullptr;

    KioskHubTab m_active_tab = KioskHubTab::GAMES;
    KioskThemePalette m_theme;

    // Cached SQLite records (reloaded only on invalidation)
    KioskConfigRecord m_cached_config;
    std::vector<CatalogItemRecord> m_cached_items;
    std::vector<MachineRecord> m_cached_machines;
    std::vector<OSDistributionRecord> m_cached_os_dists;
    std::vector<MediaPoolRecord> m_cached_media;

    // Settings editor draft state
    bool m_settings_draft_loaded = false;
    KioskConfigRecord m_settings_draft;
    char m_settings_hotkey_buf[32] = {0};

    // Toast notification state
    std::string m_toast_message;
    float m_toast_timer = 0.0f;
    enum { kMaxQueuedToasts = 4 };
    struct QueuedToast {
        std::string message;
        float duration_sec = 3.0f;
        std::function<bool()> claim; // Run as it is first drawn; false drops it
    };
    std::deque<QueuedToast> m_toast_queue; // Main thread only
    bool m_toast_is_interrupt = false;                         // The current toast came from InterruptToast
    std::pair<std::string, float> m_suspended_toast;           // Interrupted toast + time left; empty = none
    std::function<bool()> m_toast_claim;     // The active toast's claim, until it is first drawn
    std::function<bool()> m_suspended_claim; // The suspended toast's, if it was never drawn
    uint32_t m_last_frame_ticks = 0;
};

#endif // DOSBOX_KIOSK_UI_H
