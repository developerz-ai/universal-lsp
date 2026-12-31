// The engine's background pool and the task plumbing both pools share
// (docs/engine/concurrency.md, spec §6.3–6.4). The interactive pool, which
// queues per workspace, is interactive_pool.hpp.
//   BackgroundPool  — one shared FIFO; workers take it in windows of 16 tasks,
//     largest estimated cost first (LPT), so one huge file queued last does
//     not become the tail every other worker idles behind.
//
// Threads are `std::jthread`, joined on destruction; never detached. A task is
// `void(std::stop_token)`; its token fires on `TaskHandle::cancel()` and on
// pool shutdown. A task cancelled before it starts never runs. Destroying a
// pool cancels what is queued and joins what is running.
#ifndef ULSP_ENGINE_CORE_THREAD_POOL_HPP
#define ULSP_ENGINE_CORE_THREAD_POOL_HPP

#include "engine/core/error.hpp"

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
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
    std::packaged_task<void(const std::stop_token&, const std::function<void()>&)> body;
    std::stop_source stop;
    std::uint64_t cost = 0;

    /// `ran` is called when the work has returned or thrown, and before its handle says so.
    void run(const std::function<void()>& ran = [] {}) { body(stop.get_token(), ran); }
};

/// Calls `call` on the way out, however the work ends.
class AtEnd {
public:
    explicit AtEnd(const std::function<void()>& call) : call_(call) {}

    ~AtEnd() { call_(); }

    AtEnd(const AtEnd&) = delete;
    AtEnd& operator=(const AtEnd&) = delete;
    AtEnd(AtEnd&&) = delete;
    AtEnd& operator=(AtEnd&&) = delete;

private:
    const std::function<void()>& call_;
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
    task.body =
        decltype(task.body)([fn = std::forward<F>(fn)](const std::stop_token& stop,
                                                       const std::function<void()>& ran) mutable {
            const AtEnd at_end(ran); // the handle is complete once this returned
            if (stop.stop_requested()) {
                throw Cancelled("core::WorkerPool", "task cancelled before it started",
                                "expected after TaskHandle::cancel() or pool shutdown");
            }
            fn(stop);
        });
    return task;
}

/// The background pool's queue and the threads that drain it, in LPT windows. It has one from the
/// start and always. Whoever pushes a task that no idle worker is left for starts another, up to
/// `threads`; at `rest` all end but the one that worked last. One task after another starts none:
/// a worker is idle before the handle of its task is complete, so who waited for that and pushes
/// the next at once finds it.
///
/// A thread keeps what its first task built, an arena of 1 MiB, a parser, a Lua state: so a burst
/// finds the workers of the one before, and what a pool holds with nothing to do is one of each.
///
/// A thread begins with the priority of who starts it, and cannot rise (Linux): nobody lowered may
/// push to a lane of normal priority.
class Lane {
public:
    static constexpr std::size_t lpt_window = 16;

    /// Throws IoError when the system gives it no thread at all; with fewer than `threads` it
    /// goes on.
    Lane(std::size_t threads, Priority priority);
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
    /// `request_stop()`, `TaskHandle::cancel()` included. Idempotent.
    void cancel();

    /// Has every idle worker collect its own heap, soon after; a busy one does when it
    /// goes idle.
    void release_free_heaps();

    bool rest();

    /// True on one of this lane's worker threads.
    bool owns_this_thread() const noexcept;

private:
    /// Phase one: refuses new work, completes every queued handle as `Cancelled`.
    void cancel_queued();
    /// Phase two: fires the running tasks' stop tokens and wakes idle workers.
    void stop_running();
    /// `released`: the value of `release_` when the worker was started.
    void work(const std::stop_token& stop, std::size_t slot, std::uint64_t released);
    /// The worker of `slot` is done with its task.
    void ran(std::size_t slot);
    std::optional<QueuedTask> pop_locked();
    /// The thread that ended and had its slot, if one did: to join once the lock is released.
    /// Throws IoError when the system gives no thread.
    std::jthread start_worker_locked();
    /// The same, if a task waits that no idle worker is left for.
    std::jthread start_if_short_locked();

    Priority priority_;
    /// Of the thread that made the lane (Linux): a worker that another one starts begins lower.
    int nice_;
    std::mutex mutex_;
    /// Workers without a task, those too that did not come yet to ask for one.
    std::size_t idle_ = 0;
    /// Whether a task ran since the last `rest`, and the slot of the worker that ran the last one.
    bool worked_ = false;
    std::size_t last_ = 0;
    /// Every worker but that one is to end. Until the next push.
    bool resting_ = false;
    std::condition_variable_any ready_;
    bool stopping_ = false;
    /// Bumped by `release_free_heaps`: a worker that has not seen this value collects.
    std::uint64_t release_ = 0;
    std::deque<QueuedTask> fifo_;
    std::deque<QueuedTask> window_;
    std::vector<std::stop_source> running_;
    /// Sized with `running_`: `cancel()` copies the running sources here under
    /// the lock and requests stop after releasing it, allocating nothing.
    std::vector<std::stop_source> to_stop_;
    /// Of `threads_`: those without a worker.
    std::vector<std::size_t> free_slots_;
    /// Changes under the lock until `stopping_`. Last: joined before the rest is destroyed.
    std::vector<std::jthread> threads_;
};

} // namespace detail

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

    /// Has every worker give back the heap it holds free, idle ones too: what other threads
    /// freed of a sleeping worker's heap stays resident until its own allocator runs
    /// (core/heap.hpp). Returns at once.
    void release_free_heaps() { lane_.release_free_heaps(); }

    /// For who owns the pool, again and again (WorkspaceHost at its ticks): once a call finds
    /// nothing to do and that no task ran since the one before, every worker but one ends. True
    /// when some have ended since: what their heaps held goes back to the system with another
    /// thread's collection, and not before (core/heap.hpp).
    bool rest() { return lane_.rest(); }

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

/// `thread_count` for this machine: hardware_concurrency and the CPU limit of this
/// process's cgroup, under `max_threads_env`.
std::size_t available_threads(const char* max_threads_env);

/// `available_threads` under the `ULSP_MAX_THREADS` environment variable.
std::size_t default_thread_count();

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_THREAD_POOL_HPP
