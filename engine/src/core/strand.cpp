#include "engine/core/strand.hpp"

#include <limits>

namespace ulsp::core {

Strand::~Strand() {
    TaskHandle last;
    {
        const std::scoped_lock lock(mutex_);
        last = drain_;
    }
    if (!last.valid()) {
        return;
    }
    try {
        last.wait();
    } catch (const Cancelled&) {
        // The pool shut down first and dropped the drain; nothing will run the
        // queue, and the owner is tearing down anyway.
        return;
    }
}

void Strand::enqueue(std::packaged_task<void()> work) {
    const std::scoped_lock lock(mutex_);
    queue_.push_back(std::move(work));
    if (scheduled_) {
        return;
    }
    scheduled_ = true;
    // Highest cost: within its LPT window the committer goes first, so commits
    // are not queued behind the parses that produce them.
    drain_ = pool_.submit(std::numeric_limits<std::uint64_t>::max(),
                          [this](const std::stop_token&) { drain(); });
}

void Strand::drain() {
    for (;;) {
        std::packaged_task<void()> next;
        {
            const std::scoped_lock lock(mutex_);
            if (queue_.empty()) {
                scheduled_ = false;
                return;
            }
            next = std::move(queue_.front());
            queue_.pop_front();
        }
        next();
    }
}

} // namespace ulsp::core
