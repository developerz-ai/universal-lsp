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
// What may run is kept apart from what is blocked: `pop` looks at one key and
// one task, however many wait for their serial or their key's cap, because
// every session's submissions wait for the lock it runs under.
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
#include <string>
#include <string_view>

namespace ulsp::core::detail {

class FairQueue {
    struct Entry {
        /// The order tasks came in, over the whole queue.
        std::uint64_t arrival = 0;
        std::optional<std::uint32_t> serial;
        QueuedTask task;
    };

    struct Key {
        /// Tasks that wait for nothing but the cap, by arrival: at most one per serial.
        std::map<std::uint64_t, Entry> ready;
        /// Every serial with a task ready or running, and the tasks behind that one.
        std::map<std::uint32_t, std::deque<Entry>> serials;
        /// Its queued tasks: those ready and those behind a serial.
        std::size_t waiting = 0;
        std::size_t running = 0;
        /// Its place in the line, kept while it has tasks queued.
        std::uint64_t turn = 0;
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
    bool runnable() const noexcept { return !line_.empty(); }

    /// Tasks queued, running ones not counted.
    std::size_t waiting() const noexcept { return waiting_; }

    /// Queued tasks `pop` and `done` have looked at so far: what they cost.
    std::size_t looked_at() const noexcept { return looked_at_; }

    /// Every queued task, in no particular order; the queue is empty after.
    std::deque<QueuedTask> take_all();

private:
    /// Puts `key` in the line at its turn when one of its tasks may run, else takes it out.
    void place(Keys::iterator key);

    std::size_t cap_;
    std::size_t waiting_ = 0;
    std::size_t looked_at_ = 0;
    /// The last arrival or turn given out.
    std::uint64_t last_ = 0;
    Keys keys_;
    /// The keys with a task that may run now, by turn: the next to be served first.
    std::map<std::uint64_t, Keys::iterator> line_;
};

} // namespace ulsp::core::detail

#endif // ULSP_ENGINE_CORE_FAIR_QUEUE_HPP
