#ifndef DOSBOX_KIOSK_FRONTEND_H
#define DOSBOX_KIOSK_FRONTEND_H

#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

typedef union SDL_Event SDL_Event;
struct KioskContext;
class KioskManager;

// What the kiosk core (KioskManager) needs from its presentation layer. The UI provides the
// implementation (KioskUI::GetFrontend) and sdlmain installs it with
// KioskManager::SetFrontend(); without one the core runs headless. Core code never includes
// ui/ headers. All calls are made on the main thread, never during static teardown
// (~KioskManager detaches the frontend first).
class KioskFrontend {
public:
    virtual ~KioskFrontend() {}

    // Context setup only (no window yet). The frontend serves manager (and its core) from now
    // on; manager outlives the frontend's use of it.
    virtual bool InitializeHeadless(KioskManager& manager) = 0;
    virtual void Shutdown() = 0;                   // Background jobs have already finished
    virtual bool HasDisplay() const = 0;           // A window/GL backend is attached
    virtual std::string GetToolkitVersion() const = 0;

    virtual void OnCatalogChanged() = 0;           // Drop cached catalog views
    virtual void OnPreBootLoopBegin() = 0;         // The pre-boot hub loop starts / ends
    virtual void OnPreBootLoopEnd() = 0;
    virtual void OnInputDeviceEvent(const SDL_Event& event) = 0; // Controller/joystick hotplug
    virtual void OnEnterRuntimeOverlay() = 0;
};

struct KioskNotice {
    std::string message;
    float duration_sec = 3.0f;
    bool interrupt = false; // Shown at once, ahead of the current toast (PostNow)
    // Run by the UI (main thread) just before it first displays the notice; false drops it. A
    // notice this process never displays (it re-execs into a game first) is never claimed.
    std::function<bool()> claim;
};

// Thread-safe queue of user-facing notices (toasts). Core services and worker threads post;
// the UI drains it on the main thread each frame. Bounded: when nothing drains it (during a
// guest session) only the newest notices are kept.
class KioskNotices {
public:
    // Shown after whatever toast is on screen (informational: USB scans, startup warnings)
    static void Post(const std::string& message, float duration_sec = 3.0f) {
        Push(message, duration_sec, false);
    }
    // The same, shown only if claim succeeds when it is about to be displayed (e.g. "announce
    // once per boot")
    static void Post(const std::string& message, float duration_sec, std::function<bool()> claim) {
        Push(message, duration_sec, false, std::move(claim));
    }
    // Shown at once, the current toast resuming after it: the direct answer to something the
    // user just did (a refused launch), which must not wait behind an older toast
    static void PostNow(const std::string& message, float duration_sec = 3.0f) {
        Push(message, duration_sec, true);
    }

    // Moves every queued notice into out (oldest first); returns false when there were none
    static bool TakeAll(std::vector<KioskNotice>& out) {
        out.clear();
        State& s = GetState();
        std::lock_guard<std::mutex> lock(s.mutex);
        if (s.queue.empty()) return false;
        out.assign(s.queue.begin(), s.queue.end());
        s.queue.clear();
        return true;
    }

private:
    static void Push(const std::string& message, float duration_sec, bool interrupt,
                     std::function<bool()> claim = std::function<bool()>()) {
        if (message.empty()) return;
        State& s = GetState();
        std::lock_guard<std::mutex> lock(s.mutex);
        KioskNotice n;
        n.message = message;
        n.duration_sec = duration_sec;
        n.interrupt = interrupt;
        n.claim = std::move(claim);
        s.queue.push_back(n);
        while (s.queue.size() > kMaxQueued) s.queue.pop_front();
    }

    enum { kMaxQueued = 16 };
    struct State {
        std::mutex mutex;
        std::deque<KioskNotice> queue;
    };
    static State& GetState() {
        // Deliberately leaked: worker threads (USB scan) may still post during static teardown
        static State* state = new State;
        return *state;
    }
};

#endif // DOSBOX_KIOSK_FRONTEND_H
