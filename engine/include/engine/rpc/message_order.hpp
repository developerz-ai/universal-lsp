// When each worker message of one session may start, without its threads, so the
// order it promises is tested by counting (docs/engine/concurrency.md).
//
//   ahead    work every later message depends on: none of them starts before it is
//            done (LSP: the workspace folders)
//   writes   changes state the session's messages share (LSP: the text of a document)
//   reads    reads that state: starts once every `writes` that came before it is done
//   serial   messages of one key start in the order they came. The pool sees to that
//            for those it has, so what comes after a `reads` that waits here waits too
//
// A message only ever waits for ones that came before it, so none waits for ever. What
// waits does so here, on no worker.
//
// Not thread-safe: the dispatcher calls it under its own lock.
#ifndef ULSP_ENGINE_RPC_MESSAGE_ORDER_HPP
#define ULSP_ENGINE_RPC_MESSAGE_ORDER_HPP

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <stop_token>
#include <string>

namespace ulsp::rpc {

/// What a message does with the state its session's messages share.
enum class Shared : std::uint8_t { untouched, writes, reads };

namespace detail {

class MessageOrder {
public:
    /// What `done` needs to know about a job `next` handed out.
    struct Ticket {
        /// Its place among the session's messages.
        std::uint64_t arrival = 0;
        Shared shared = Shared::untouched;
        bool ahead = false;
    };

    struct Job {
        std::string queue; // the pool's
        std::optional<std::uint32_t> serial;
        Ticket ticket; // `arrival` is given by `add`
        std::function<void(const std::stop_token& pool_stop)> run;
    };

    /// The session's next message.
    void add(Job job);

    /// The next one to give to the pool; nullopt while every message left waits.
    std::optional<Job> next();

    /// The job `ticket` came with has run.
    void done(const Ticket& ticket);

private:
    /// Everything ahead of `job` is done: it starts, or waits for what it reads.
    void admit(Job job);
    /// Nothing of `job`'s serial waits before it either.
    void place(Job job);
    /// The `reads` that kept the later jobs of `serial` waiting starts: so may they.
    void follow(std::uint32_t serial);

    std::uint64_t arrivals_ = 0;
    /// Work ahead has started and is not done; what came after it.
    bool ahead_ = false;
    std::deque<Job> held_;
    /// The arrivals of the `writes` that are not done.
    std::set<std::uint64_t> writes_;
    /// The `reads` that wait for one of those, by arrival.
    std::map<std::uint64_t, Job> reads_;
    /// Each serial with a job in `reads_`, and the jobs of it that came later.
    std::map<std::uint32_t, std::deque<Job>> behind_;
    std::deque<Job> ready_;
};

} // namespace detail
} // namespace ulsp::rpc

#endif // ULSP_ENGINE_RPC_MESSAGE_ORDER_HPP
