// The engine's two worker pools (docs/engine/concurrency.md, spec §6.3–6.4).
//   InteractivePool — one FIFO lane per worker; a document is routed to the
//     same worker every time (sticky), so its syntax tree needs no lock.
//   BackgroundPool  — one shared FIFO; workers take it in windows of 16 tasks,
//     largest estimated cost first (LPT), so one huge file queued last does
//     not become the tail every other worker idles behind.
// FIFO per pool, deliberately: no cross-session fairness (CLAUDE.md, rejected).
//
// Threads are `std::jthread`, joined on destruction; never detached. A task is
// `void(std::stop_token)`; its token fires on `TaskHandle::cancel()` and on
// pool shutdown. A task cancelled before it starts never runs. Destroying a
// pool cancels what is queued and joins what is running.
#ifndef ULSP_ENGINE_CORE_THREAD_POOL_HPP
#define ULSP_ENGINE_CORE_THREAD_POOL_HPP

#include "engine/core/error.hpp"
#include "engine/core/strong_id.hpp"

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace ulsp::core {

class TaskHandle;

/// Scheduling class of a pool's threads. `background`: below interactive work
/// in the OS scheduler, so one workspace's indexing on every core cannot
/// starve another's queries (ADR 0015). Linux: nice +10 relative to the
/// creating thread (capped at 19) and I/O best-effort level 7 — lower, never
/// starved (docs/engine/daemon.md, "Resource footprint"). macOS: the lowest place
/// in the default QoS class, its I/O never throttled. Best effort: where the
/// platform refuses, the threads run at normal priority.
enum class Priority : std::uint8_t { normal, background };

namespace detail {

struct QueuedTask {
    std::packaged_task<void(std::stop_token)> run;
    std::stop_source stop;
    std::uint64_t cost = 0;
};

TaskHandle handle_for(QueuedTask& task);

} // namespace detail

/// The caller's view of a submitted task.
class TaskHandle {
public:
    TaskHandle() = default;

    /// Requests stop: a queued task will not run, a running one sees its token fire.
    void cancel() noexcept { stop_.request_stop(); }

    bool valid() const noexcept { return done_.valid(); }

    bool done() const;
    /// Blocks until the task finished. Rethrows what it threw; throws
    /// `Cancelled` when it was cancelled before it started.
    void wait() const;

private:
    friend TaskHandle detail::handle_for(detail::QueuedTask& task);

    TaskHandle(std::stop_source stop, std::shared_future<void> done)
        : stop_(std::move(stop)), done_(std::move(done)) {}

    std::stop_source stop_;
    std::shared_future<void> done_;
};

namespace detail {

/// Wraps `fn` so a task whose stop was requested before it started stores
/// `Cancelled` in its handle instead of running.
template <class F>
QueuedTask make_task(F&& fn, std::uint64_t cost) {
    QueuedTask task;
    task.cost = cost;
    task.run = std::packaged_task<void(std::stop_token)>(
        [fn = std::forward<F>(fn)](const std::stop_token& stop) mutable {
            if (stop.stop_requested()) {
                throw Cancelled("core::WorkerPool", "task cancelled before it started",
                                "expected after TaskHandle::cancel() or pool shutdown");
            }
            fn(stop);
        });
    return task;
}

/// A queue and the threads that drain it. LPT windows only for the background lane.
class Lane {
public:
    static constexpr std::size_t lpt_window = 16;

    Lane(std::size_t threads, bool lpt, Priority priority = Priority::normal);
    /// `cancel()`, then join.
    ~Lane();
    Lane(const Lane&) = delete;
    Lane& operator=(const Lane&) = delete;
    Lane(Lane&&) = delete;
    Lane& operator=(Lane&&) = delete;

    /// A task pushed once shutdown began is never queued: its handle completes
    /// as `Cancelled` before `push` returns, on the pushing thread.
    void push(QueuedTask task);

    /// Shutdown without joining: `cancel_queued()`, then `stop_running()`.
    /// Nothing runs under the lock. A stop callback runs on this thread, so it
    /// may wait on a queued handle (already completed by phase one) but never
    /// on a running task that ends only on stop — the same rule as for any
    /// `request_stop()`, `TaskHandle::cancel()` included. Idempotent. A pool
    /// with several lanes runs each phase across all of them before the next
    /// and joins none until both are done, so task bodies on different lanes
    /// may wait for each other.
    void cancel();
    /// Phase one: refuses new work, completes every queued handle as `Cancelled`.
    void cancel_queued();
    /// Phase two: fires the running tasks' stop tokens and wakes idle workers.
    void stop_running();

    /// True on one of this lane's worker threads.
    bool owns_this_thread() const noexcept;

private:
    void work(const std::stop_token& stop, std::size_t slot);
    std::optional<QueuedTask> pop_locked();

    const bool lpt_;
    std::mutex mutex_;
    std::condition_variable_any ready_;
    bool stopping_ = false;
    std::deque<QueuedTask> fifo_;
    std::deque<QueuedTask> window_;
    std::vector<std::stop_source> running_;
    /// Sized with `running_`: `cancel()` copies the running sources here under
    /// the lock and requests stop after releasing it, allocating nothing.
    std::vector<std::stop_source> to_stop_;
    std::vector<std::jthread> threads_; // last: joined before the rest is destroyed
};

} // namespace detail

class InteractivePool {
public:
    explicit InteractivePool(std::size_t threads);

    /// Cancels every lane, then joins them: a lane joined before the others
    /// were stopped would wait on tasks that only end by cancellation.
    ~InteractivePool();
    InteractivePool(const InteractivePool&) = delete;
    InteractivePool& operator=(const InteractivePool&) = delete;
    InteractivePool(InteractivePool&&) = delete;
    InteractivePool& operator=(InteractivePool&&) = delete;

    /// Runs `fn` on the worker that owns `document` — always the same one.
    template <class F>
    TaskHandle submit(FileId document, F&& fn) {
        auto task = detail::make_task(std::forward<F>(fn), 0);
        TaskHandle handle = detail::handle_for(task);
        lanes_[worker_for(document)]->push(std::move(task));
        return handle;
    }

    std::size_t worker_for(FileId document) const noexcept;

    std::size_t size() const noexcept { return lanes_.size(); }

    /// Has every worker hand its free heap back, once it has nothing to do.
    /// What another thread frees of a worker's heap (a workspace unloaded, its
    /// snapshots decoded here) stays resident until that worker's allocator
    /// runs again, and an idle worker's never does. Returns at once.
    void release_free_heaps();

private:
    std::vector<std::unique_ptr<detail::Lane>> lanes_;
};

class BackgroundPool {
public:
    explicit BackgroundPool(std::size_t threads, Priority priority = Priority::normal);

    /// `cost` is the scheduling estimate (bytes to parse, say); only its order matters.
    template <class F>
    TaskHandle submit(std::uint64_t cost, F&& fn) {
        auto task = detail::make_task(std::forward<F>(fn), cost);
        TaskHandle handle = detail::handle_for(task);
        lane_.push(std::move(task));
        return handle;
    }

    std::size_t size() const noexcept { return threads_; }

    /// True when called from one of this pool's workers.
    bool runs_on_this_thread() const noexcept { return lane_.owns_this_thread(); }

private:
    std::size_t threads_;
    detail::Lane lane_;
};

/// `min(hardware, cgroup CPU quota, ULSP_MAX_THREADS)`, at least 1. Pure: the
/// inputs are read by `default_thread_count`. A malformed `max_threads_env`
/// is a `ConfigError` — a typo must not silently mean "all cores".
std::size_t thread_count(unsigned hardware, std::optional<unsigned> cgroup_cpus,
                         const char* max_threads_env);

/// Parses cgroup v2 `cpu.max` ("<quota> <period>" or "max <period>") into
/// whole CPUs, rounded up; nullopt when unlimited. Garbage is a `ConfigError`.
std::optional<unsigned> parse_cgroup_cpu_max(std::string_view contents);

/// The effective cgroup v2 CPU limit: the tightest `cpu.max` from this
/// process's cgroup up to `cgroup_root` — a child's `max` inherits its
/// parent's quota. `proc_self_cgroup` is /proc/self/cgroup's contents; nullopt
/// without a v2 (`0::`) line or without any finite quota on the way up.
std::optional<unsigned> cgroup_cpu_limit(const std::filesystem::path& cgroup_root,
                                         std::string_view proc_self_cgroup);

/// Reads the live inputs: hardware_concurrency, this process's cgroup v2
/// CPU limit, and the `ULSP_MAX_THREADS` environment variable.
std::size_t default_thread_count();

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_THREAD_POOL_HPP
