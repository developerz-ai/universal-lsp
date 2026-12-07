#include "engine/core/strand.hpp"

#include <cstdio>
#include <cstdlib>
#include <limits>
#include <new>

namespace ulsp::core {

Strand::~Strand() {
    {
        const std::scoped_lock lock(mutex_);
        if (!drain_.valid()) {
            return; // nothing was ever posted
        }
    }
    if (pool_.runs_on_this_thread()) {
        // Waiting here can never end on a one-worker pool: the drain is queued
        // behind the very task doing the waiting. Die loudly instead of hanging.
        (void)std::fputs("ulsp: fatal: core::Strand destroyed on a worker of the pool it runs "
                         "on; destroy a strand from outside its pool\n",
                         stderr);
        std::abort();
    }
    for (;;) {
        TaskHandle pending;
        {
            const std::scoped_lock lock(mutex_);
            if (!scheduled_) {
                return;
            }
            pending = drain_; // a drain that yielded has already scheduled its successor
        }
        try {
            pending.wait();
        } catch (const Cancelled&) {
            // The pool shut down first and dropped the drain; nothing will run
            // the queue, and the owner is tearing down anyway.
            return;
        }
    }
}

TaskHandle Strand::submit_drain() {
    // Highest cost: within its LPT window the committer goes first, so commits
    // are not queued behind the parses that produce them.
    return pool_.submit(std::numeric_limits<std::uint64_t>::max(),
                        [this](const std::stop_token&) { drain(); });
}

void Strand::enqueue(std::packaged_task<void()> work) {
    const std::scoped_lock lock(mutex_);
    if (!scheduled_) {
        // Submit before queueing, so a throw leaves no trace: a failed submit
        // changed nothing, and after a failed push the drain finds the queue
        // empty and clears `scheduled_`.
        drain_ = submit_drain();
        scheduled_ = true;
    }
    queue_.push_back(std::move(work));
}

bool Strand::yield_locked() {
    try {
        drain_ = submit_drain();
        return true;
    } catch (const std::bad_alloc&) {
        // No memory to yield with: keep draining on this worker. Order and
        // progress hold; only the pool's other jobs wait longer.
        return false;
    }
}

void Strand::drain() {
    for (std::size_t ran = 0;; ++ran) {
        std::packaged_task<void()> next;
        {
            const std::scoped_lock lock(mutex_);
            if (queue_.empty()) {
                scheduled_ = false;
                return;
            }
            // After a batch, hand the worker back: work that keeps posting to
            // the strand must not starve jobs queued on the pool. The successor
            // drain continues from the queue's front, so post order holds.
            if (ran >= batch && yield_locked()) {
                return;
            }
            next = std::move(queue_.front());
            queue_.pop_front();
        }
        next();
    }
}

} // namespace ulsp::core
