// The interactive pool's scheduling, without its threads (ADR 0023), so the
// order it promises is tested by counting, not by timing.
//
//   per key    every task is queued under a key (the workspace it is about);
//              FIFO within a key
//   in turn    a free worker takes the next task of the next key with one that
//              may run, and that key goes to the back of the line: another key
//              is served before this one is served twice
//   capped     at most `cap` tasks of one key run at once; its further tasks
//              wait in its queue, never on a worker
//   serial     tasks of one key with equal serial numbers (an LSP document's
//              messages) never overlap and start in the order they came;
//              other tasks of that key may pass one that waits for its serial
//
// Not thread-safe: the pool calls it under its own lock.
#ifndef ULSP_ENGINE_CORE_FAIR_QUEUE_HPP
#define ULSP_ENGINE_CORE_FAIR_QUEUE_HPP

#include "engine/core/thread_pool.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>

namespace ulsp::core::detail {

class FairQueue {
    struct Entry {
        std::optional<std::uint32_t> serial;
        QueuedTask task;
    };

    struct Key {
        std::deque<Entry> waiting;
        std::size_t running = 0;
        /// The serial numbers of this key's running tasks.
        std::set<std::uint32_t> busy;
    };

    using Keys = std::map<std::string, Key, std::less<>>;

public:
    /// What `done` needs to know about a task `pop` handed out.
    class Ticket {
    public:
        Ticket() = default;

    private:
        friend class FairQueue;

        Ticket(Keys::iterator key, std::optional<std::uint32_t> serial)
            : key_(key), serial_(serial) {}

        Keys::iterator key_;
        std::optional<std::uint32_t> serial_;
    };

    struct Taken {
        QueuedTask task;
        Ticket ticket;
    };

    /// `cap` (>= 1): tasks of one key that run at once. Zero is an InvariantError.
    explicit FairQueue(std::size_t cap);

    void push(std::string_view key, std::optional<std::uint32_t> serial, QueuedTask task);

    /// The next task to run, now counted as running; nullopt when none may run.
    std::optional<Taken> pop();

    /// The task `ticket` came with finished.
    void done(const Ticket& ticket);

    /// A task may run now: `pop` would return one.
    bool runnable() const;

    /// Tasks queued, running ones not counted.
    std::size_t waiting() const noexcept { return waiting_; }

    /// Every queued task, in no particular order; the queue is empty after.
    std::deque<QueuedTask> take_all();

private:
    /// The first task of `key` that may run now; `waiting.end()` when none.
    std::deque<Entry>::iterator next_of(Key& key) const;
    /// The position in `turns_` of the first key with a task that may run.
    std::optional<std::size_t> next_turn() const;

    std::size_t cap_;
    std::size_t waiting_ = 0;
    Keys keys_;
    /// Keys with queued tasks, the next to be served first.
    std::deque<Keys::iterator> turns_;
};

} // namespace ulsp::core::detail

#endif // ULSP_ENGINE_CORE_FAIR_QUEUE_HPP
