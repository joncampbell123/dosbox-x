#ifndef DOSBOX_KIOSK_JOB_WORKER_H
#define DOSBOX_KIOSK_JOB_WORKER_H

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

// The kiosk's single background job thread (imports, disk-image software scans). Jobs run
// one at a time in submission order, so two long-running writers never compete for the same
// image or the DB. The thread starts on the first Submit(). KioskManager::Shutdown() calls
// Shutdown() before the catalog DB closes.
//
// Submit() may be called from any thread; Shutdown() from the main thread only. A job must
// not wait for the worker to become idle (it is itself running).
class KioskJobWorker {
public:
    enum class JobKind {
        MUST_FINISH, // Runs even when queued at shutdown (imports: never left half-written)
        DROPPABLE    // Discarded if it has not started by shutdown (read-mostly scans)
    };

    static KioskJobWorker& GetInstance();

    // Queues job to run on the worker thread. Returns false when the worker is shutting down
    // or its thread cannot be started. Exceptions thrown by a job are logged and swallowed.
    bool Submit(const std::string& name, std::function<void()> job, JobKind kind = JobKind::MUST_FINISH);

    // Discards queued DROPPABLE jobs, runs the queued MUST_FINISH ones and joins the thread.
    // Submit() afterwards starts a fresh worker (re-initialization, tests).
    void Shutdown();

    // True when no job is queued or running. WaitForIdle() blocks up to timeout_ms for that.
    bool IsIdle() const;
    bool WaitForIdle(uint32_t timeout_ms) const;

    // Diagnostics (tests)
    uint64_t GetCompletedJobCount() const { return m_completed.load(); }
    uint64_t GetDroppedJobCount() const { return m_dropped.load(); }
    bool IsStopping() const;      // Shutdown() has begun and the worker is finishing up

private:
    friend class KioskCore; // Owns the instances (kiosk_core.h)
    KioskJobWorker() = default;
    ~KioskJobWorker(); // Static teardown: only the running job finishes; queued jobs are discarded
    KioskJobWorker(const KioskJobWorker&) = delete;
    KioskJobWorker& operator=(const KioskJobWorker&) = delete;

    struct Job {
        std::string name;
        std::function<void()> fn;
        JobKind kind;
    };

    void WorkerLoop();
    void StopAndJoin(bool keep_must_finish_jobs);

    mutable std::mutex m_mutex;
    std::condition_variable m_work_cv;
    mutable std::condition_variable m_idle_cv;
    std::deque<Job> m_queue;      // Guarded by m_mutex
    bool m_running_job = false;   // Guarded by m_mutex
    bool m_stop = false;          // Guarded by m_mutex: run what is left in the queue, then exit
    std::thread m_thread;         // Created under m_mutex; joined by StopAndJoin()
    std::atomic<uint64_t> m_completed{0};
    std::atomic<uint64_t> m_dropped{0};
};

#endif // DOSBOX_KIOSK_JOB_WORKER_H
