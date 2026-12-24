// Syntax diagnostics, pushed: a document's ERROR / MISSING nodes are
// published once its edits go quiet for the configured delay (150 ms by
// default) — typing does not flash errors at every keystroke, and a burst of
// edits publishes once, for its last version.
//
// One owner task (a one-thread BackgroundPool) waits for the earliest due
// document; time is the injected clock's, so a test advances a FakeClock and
// waits for the notification — never sleeps.
#ifndef ULSP_ENGINE_SRC_LSP_DIAGNOSTICS_HPP
#define ULSP_ENGINE_SRC_LSP_DIAGNOSTICS_HPP

#include "engine/core/clock.hpp"
#include "engine/core/thread_pool.hpp"
#include "lsp/documents.hpp"

#include <chrono>
#include <condition_variable>
#include <functional>
#include <map>
#include <mutex>
#include <stop_token>
#include <string>

namespace ulsp::lsp::detail {

class DiagnosticsPublisher {
public:
    /// `stop` fires when the publisher is being destroyed: give up any wait. Must not
    /// throw: every document of the session is published from the one thread.
    using Publish = std::function<void(const DocView& view, const std::stop_token& stop)>;

    DiagnosticsPublisher(const core::Clock& clock, std::chrono::milliseconds delay,
                         Publish publish);
    ~DiagnosticsPublisher();
    DiagnosticsPublisher(const DiagnosticsPublisher&) = delete;
    DiagnosticsPublisher& operator=(const DiagnosticsPublisher&) = delete;
    DiagnosticsPublisher(DiagnosticsPublisher&&) = delete;
    DiagnosticsPublisher& operator=(DiagnosticsPublisher&&) = delete;

    /// `view` is the document's newest version: publish it after the delay,
    /// replacing (and restarting the wait of) anything pending for its URI.
    void schedule(ViewPtr view);

    /// The document closed: nothing pending for it is published.
    void forget(const std::string& uri);

private:
    struct Pending {
        ViewPtr view;
        std::chrono::steady_clock::time_point due;
    };

    void run(const std::stop_token& stop);

    const core::Clock& clock_;
    std::chrono::milliseconds delay_;
    Publish publish_;
    std::mutex mutex_;
    std::condition_variable_any wake_;
    std::map<std::string, Pending, std::less<>> pending_;
    std::uint64_t generation_ = 0;  // bumped by every schedule: wakes the owner
    core::BackgroundPool owner_{1}; // last: stopped and joined first
    core::TaskHandle task_;
};

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_DIAGNOSTICS_HPP
