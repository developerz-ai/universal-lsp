// The interactive pool (docs/engine/concurrency.md, ADR 0023): the workers
// every session's requests run on, shared by every workspace the process
// hosts. Requests queue per workspace (the key), workspaces take turns for a
// free worker, and one workspace holds at most half the workers
// (fair_queue.hpp). A request that waits for its workspace — a load, demand
// indexing, `settle` — waits on its worker, so a workspace whose requests all
// wait still leaves the other half to every other workspace.
//
// Threads are `std::jthread`, joined on destruction; never detached. A task
// is `void(std::stop_token)`; its token fires on `TaskHandle::cancel()` and on
// pool shutdown. A task cancelled before it starts never runs. Destroying the
// pool completes every queued handle as `Cancelled`, then stops the running
// tasks, then joins.
#ifndef ULSP_ENGINE_CORE_INTERACTIVE_POOL_HPP
#define ULSP_ENGINE_CORE_INTERACTIVE_POOL_HPP

#include "engine/core/fair_queue.hpp"
#include "engine/core/thread_pool.hpp"

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace ulsp::core {

class InteractivePool {
public:
    /// `threads` (>= 1) workers; one key runs on at most half of them (at least one).
    explicit InteractivePool(std::size_t threads);

    /// Completes what is queued as `Cancelled`, stops what runs, joins.
    ~InteractivePool();
    InteractivePool(const InteractivePool&) = delete;
    InteractivePool& operator=(const InteractivePool&) = delete;
    InteractivePool(InteractivePool&&) = delete;
    InteractivePool& operator=(InteractivePool&&) = delete;

    /// Runs `fn` under `key` (the workspace it is about), after the tasks queued
    /// under it before. Tasks of one key with the same `serial` never overlap
    /// and start in submission order, on whichever worker is free.
    template <class F>
    TaskHandle submit(std::string_view key, std::optional<std::uint32_t> serial, F&& fn) {
        auto task = detail::make_task(std::forward<F>(fn), 0);
        TaskHandle handle = detail::handle_for(task);
        push(key, serial, std::move(task));
        return handle;
    }

    std::size_t size() const noexcept { return threads_.size(); }

    /// How many tasks of one key run at once at most: half the workers, at least 1.
    std::size_t cap() const noexcept { return cap_; }

    /// Has every worker hand its free heap back, once it has nothing to do.
    /// What another thread frees of a worker's heap (a workspace unloaded, its
    /// snapshots decoded here) stays resident until that worker's allocator
    /// runs again, and an idle worker's never does. Returns at once.
    void release_free_heaps();

private:
    void push(std::string_view key, std::optional<std::uint32_t> serial, detail::QueuedTask task);
    void work(const std::stop_token& stop, std::size_t slot);

    const std::size_t cap_;
    std::mutex mutex_;
    std::condition_variable_any ready_;
    bool stopping_ = false;
    detail::FairQueue queue_;
    std::vector<std::stop_source> running_;
    /// Sized with `running_`: the destructor copies the running sources here
    /// under the lock and requests stop after releasing it.
    std::vector<std::stop_source> to_stop_;
    /// Bumped by `release_free_heaps`: a worker that has not seen this value
    /// releases its heap before it next sleeps.
    std::uint64_t release_ = 0;
    std::vector<std::jthread> threads_; // last: joined before the rest is destroyed
};

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_INTERACTIVE_POOL_HPP
