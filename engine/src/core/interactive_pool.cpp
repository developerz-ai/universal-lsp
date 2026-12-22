#include "engine/core/interactive_pool.hpp"

#include "engine/core/heap.hpp"
#include "engine/crash/crash.hpp"

#include <algorithm>

namespace ulsp::core {
namespace {

/// Completes the task's handle as `Cancelled` without running its body.
void complete_cancelled(detail::QueuedTask& task) {
    task.stop.request_stop();
    task.run(task.stop.get_token());
}

std::size_t checked(std::size_t threads) {
    if (threads == 0) {
        throw InvariantError("core::InteractivePool", "a worker pool needs at least one thread",
                             "size pools with core::thread_count(), which never returns 0");
    }
    return threads;
}

} // namespace

InteractivePool::InteractivePool(std::size_t threads)
    : cap_(std::max<std::size_t>(checked(threads) / 2, 1)), queue_(cap_),
      running_(threads, std::stop_source{std::nostopstate}),
      to_stop_(threads, std::stop_source{std::nostopstate}) {
    threads_.reserve(threads);
    for (std::size_t slot = 0; slot < threads; ++slot) {
        threads_.emplace_back([this, slot](const std::stop_token& stop) {
            const crash::ThreadScope thread("worker");
            work(stop, slot);
        });
    }
}

InteractivePool::~InteractivePool() {
    std::deque<detail::QueuedTask> queued;
    {
        const std::scoped_lock lock(mutex_);
        stopping_ = true;
        queued = queue_.take_all();
        std::ranges::copy(running_, to_stop_.begin());
    }
    // Every queued handle first: a running task's stop callback may wait on one.
    for (auto& task : queued) {
        complete_cancelled(task);
    }
    for (auto& source : to_stop_) {
        source.request_stop();
    }
    for (auto& thread : threads_) {
        thread.request_stop(); // wakes idle workers so the join can finish
    }
    threads_.clear(); // join; nothing is queued, every push from here on completes on the spot
}

void InteractivePool::push(std::string_view key, std::optional<std::uint32_t> serial,
                           detail::QueuedTask task) {
    {
        const std::scoped_lock lock(mutex_);
        if (!stopping_) {
            queue_.push(key, serial, std::move(task));
            ready_.notify_one();
            return;
        }
    }
    // Completed here, not queued: the pusher may be a worker about to wait on it.
    complete_cancelled(task);
}

void InteractivePool::release_free_heaps() {
    {
        const std::scoped_lock lock(mutex_);
        ++release_;
    }
    ready_.notify_all();
}

void InteractivePool::work(const std::stop_token& stop, std::size_t slot) {
    std::uint64_t released = 0;
    bool worked = false;
    std::unique_lock lock(mutex_);
    for (;;) {
        if (auto taken = queue_.pop()) {
            const detail::FairQueue::Ticket ticket = taken->ticket;
            running_[slot] = taken->task.stop;
            if (queue_.runnable()) {
                ready_.notify_one(); // there is more than this worker can take
            }
            lock.unlock();
            taken->task.run(taken->task.stop.get_token());
            taken.reset(); // what the task holds is released outside the lock
            worked = true;
            lock.lock();
            running_[slot] = std::stop_source{std::nostopstate};
            queue_.done(ticket);
            continue;
        }
        if (worked || released != release_) {
            // Going idle: an idle thread runs no allocator code, so what its tasks
            // freed would stay resident until it works again. Once per idle spell,
            // or once asked — never a timer (zero idle wake-ups).
            worked = false;
            released = release_;
            lock.unlock();
            release_thread_heap();
            lock.lock();
            continue;
        }
        if (!ready_.wait(lock, stop, [&] { return queue_.runnable() || released != release_; })) {
            return;
        }
    }
}

} // namespace ulsp::core
