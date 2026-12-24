// The daemon's automatic cache sweep (engine/cache/sweep.hpp): at start, then at most
// once a day, on a session arriving: an event, never a timer of its own, so the daemon at
// rest still has nothing to wake for. It runs on a thread of its own, never on the I/O
// thread: the daemon is listening before it starts, and no handshake waits for it however
// many caches it deletes, or on what disk.
#ifndef ULSP_ENGINE_SRC_DAEMON_CACHE_SWEEPER_HPP
#define ULSP_ENGINE_SRC_DAEMON_CACHE_SWEEPER_HPP

#include "engine/core/clock.hpp"
#include "engine/core/log.hpp"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <thread>

namespace ulsp::daemon {

class CacheSweeper {
public:
    /// `base` and `ttl`: DaemonConfig::cache_base, cache_ttl.
    CacheSweeper(std::filesystem::path base, std::chrono::seconds ttl, core::Logger& log,
                 const core::Clock& clock);

    /// Starts a sweep when one is due; not beside one that still runs, on a disk that
    /// does not answer. Never waits. Without a thread to run it, it stays due: a daemon that
    /// listens does not end for want of a sweep.
    void sweep_if_due();

    /// Hands a finished sweep's thread back. Never waits for one that runs.
    void reap();

    /// Waits for the sweep that runs, if one does.
    void join();

private:
    void sweep() const;

    const std::filesystem::path base_;
    const std::chrono::seconds ttl_;
    core::Logger& log_;
    const core::Clock& clock_;
    std::chrono::steady_clock::time_point next_; // the first is due at once
    std::atomic<bool> running_{false};
    std::jthread thread_; // last: joined before what it reads dies
};

} // namespace ulsp::daemon

#endif // ULSP_ENGINE_SRC_DAEMON_CACHE_SWEEPER_HPP
