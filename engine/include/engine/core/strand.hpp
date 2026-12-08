// A serial executor over the background pool: posted work runs one item at a
// time, in post order, on whichever worker is free. One per workspace — the
// committer — so the shared indexes it mutates need no lock (spec §6.4).
//
// An exception escaping posted work terminates the process: a half-applied
// commit is a corrupt index, and fail-fast beats serving it.
//
// Fair to the pool: a drain runs at most `batch` items, then yields its worker
// and resubmits itself, so work that keeps posting cannot starve queued jobs.
//
// Lifetime: declare a `Strand` after the pool it runs on, so it is destroyed
// first. Destruction waits for everything already posted — so a strand that
// ever posted must be destroyed off that pool's workers (on one, the wait could
// be for itself). Doing so aborts with a message instead of deadlocking.
#ifndef ULSP_ENGINE_CORE_STRAND_HPP
#define ULSP_ENGINE_CORE_STRAND_HPP

#include "engine/core/thread_pool.hpp"

#include <cstddef>
#include <deque>
#include <future>
#include <mutex>
#include <utility>

namespace ulsp::core {

class Strand {
public:
    explicit Strand(BackgroundPool& pool) : pool_(pool) {}

    ~Strand();
    Strand(const Strand&) = delete;
    Strand& operator=(const Strand&) = delete;
    Strand(Strand&&) = delete;
    Strand& operator=(Strand&&) = delete;

    template <class F>
    void post(F&& fn) {
        enqueue(
            std::packaged_task<void()>([fn = std::forward<F>(fn)]() mutable noexcept { fn(); }));
    }

    static constexpr std::size_t batch = 64;

private:
    void enqueue(std::packaged_task<void()> work);
    TaskHandle submit_drain();
    /// Schedules the successor drain; false when there was no memory to.
    bool yield_locked();
    void drain();

    BackgroundPool& pool_;
    std::mutex mutex_;
    std::deque<std::packaged_task<void()>> queue_;
    bool scheduled_ = false;
    TaskHandle drain_;
};

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_STRAND_HPP
