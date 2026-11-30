#include "config.h"

#if defined(C_KIOSK)

#include "job_worker.h"
#include "logging.h"

#include <chrono>
#include <exception>
#include <utility>

KioskJobWorker& KioskJobWorker::GetInstance() {
    static KioskJobWorker instance;
    return instance;
}

KioskJobWorker::~KioskJobWorker() {
    // Static teardown (e.g. exit() without KioskManager::Shutdown()): other function-local
    // statics a queued job would touch may already be gone, so run nothing new.
    StopAndJoin(/*keep_must_finish_jobs=*/false);
}

bool KioskJobWorker::Submit(const std::string& name, std::function<void()> job, JobKind kind) {
    if (!job) return false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_stop) {
            LOG_MSG("KIOSK JOBS: Rejected '%s' while shutting down", name.c_str());
            return false;
        }
        Job j;
        j.name = name;
        j.fn = std::move(job);
        j.kind = kind;
        m_queue.push_back(std::move(j));
        // Started under the lock so concurrent submitters can never create two workers; the
        // new worker blocks on m_mutex until this block ends.
        if (!m_thread.joinable()) {
            try {
                m_thread = std::thread(&KioskJobWorker::WorkerLoop, this);
            } catch (const std::exception& e) {
                m_queue.pop_back();
                m_idle_cv.notify_all();
                LOG_MSG("KIOSK JOBS: Unable to start the job worker for '%s' (%s)", name.c_str(), e.what());
                return false;
            }
        }
    }
    m_work_cv.notify_one();
    return true;
}

void KioskJobWorker::WorkerLoop() {
    std::unique_lock<std::mutex> lock(m_mutex);
    for (;;) {
        m_work_cv.wait(lock, [this]() { return m_stop || !m_queue.empty(); });
        if (m_queue.empty()) {
            return; // m_stop with nothing left to run
        }
        Job job = std::move(m_queue.front());
        m_queue.pop_front();
        m_running_job = true;
        lock.unlock();
        try {
            job.fn();
        } catch (const std::exception& e) {
            LOG_MSG("KIOSK JOBS: Job '%s' failed with an exception (%s)", job.name.c_str(), e.what());
        } catch (...) {
            LOG_MSG("KIOSK JOBS: Job '%s' failed with an unknown exception", job.name.c_str());
        }
        job.fn = std::function<void()>(); // Release captures before reporting idle
        m_completed.fetch_add(1);
        lock.lock();
        m_running_job = false;
        if (m_queue.empty()) {
            m_idle_cv.notify_all();
        }
    }
}

void KioskJobWorker::StopAndJoin(bool keep_must_finish_jobs) {
    std::thread worker;
    std::deque<Job> discarded; // Destroyed outside the lock
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_thread.joinable()) return;
        if (m_thread.get_id() == std::this_thread::get_id()) {
            LOG_MSG("KIOSK JOBS: Shutdown requested from a job; ignored");
            return; // A job cannot join its own thread
        }
        std::deque<Job> kept;
        while (!m_queue.empty()) {
            Job j = std::move(m_queue.front());
            m_queue.pop_front();
            if (keep_must_finish_jobs && j.kind == JobKind::MUST_FINISH) {
                kept.push_back(std::move(j));
            } else {
                discarded.push_back(std::move(j));
            }
        }
        m_queue.swap(kept);
        m_dropped.fetch_add(discarded.size());
        if (m_running_job || !m_queue.empty()) {
            LOG_MSG("KIOSK JOBS: Finishing %u background job(s) before exit (%u dropped)",
                    static_cast<unsigned int>(m_queue.size() + (m_running_job ? 1u : 0u)),
                    static_cast<unsigned int>(discarded.size()));
        }
        m_stop = true;
        worker.swap(m_thread);
    }
    m_work_cv.notify_all();
    worker.join();
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_stop = false;
    }
    m_idle_cv.notify_all();
}

void KioskJobWorker::Shutdown() {
    StopAndJoin(/*keep_must_finish_jobs=*/true);
}

bool KioskJobWorker::IsStopping() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_stop;
}

bool KioskJobWorker::IsIdle() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_queue.empty() && !m_running_job;
}

bool KioskJobWorker::WaitForIdle(uint32_t timeout_ms) const {
    std::unique_lock<std::mutex> lock(m_mutex);
    return m_idle_cv.wait_for(lock, std::chrono::milliseconds(timeout_ms), [this]() {
        return m_queue.empty() && !m_running_job;
    });
}

#endif // defined(C_KIOSK)
