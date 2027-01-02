// Syntax diagnostics, pushed: a document's ERROR / MISSING nodes are
// published once its edits go quiet for the configured delay (150 ms by
// default) — typing does not flash errors at every keystroke, and a burst of
// edits publishes once, for its last version. What the index has to add waits for
// no index: published while one is not complete, a document is looked at once more
// when it is, and told again only if there is more to tell.
//
// A client that pulls (diagnostics_report.cpp) is pushed nothing. The same thread looks again at
// what it was told, after a save and when an index becomes complete, and has it ask anew where the
// index says something else by then.
//
// One owner task (a one-thread BackgroundPool) waits for the earliest due
// document; time is the injected clock's, so a test advances a FakeClock and
// waits for the notification — never sleeps.
#ifndef ULSP_ENGINE_SRC_LSP_DIAGNOSTICS_HPP
#define ULSP_ENGINE_SRC_LSP_DIAGNOSTICS_HPP

#include "engine/core/clock.hpp"
#include "engine/core/hash.hpp"
#include "engine/core/thread_pool.hpp"
#include "lsp/documents.hpp"
#include "lsp/features.hpp"

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

namespace ulsp::lsp::detail {

class DiagnosticsPublisher {
public:
    /// What a document was told of its index.
    struct Told {
        std::vector<IndexDiagnostic> found;
        /// Of the text that it was told of, for a file that the client did not open: nobody says
        /// that it has another one by now.
        core::Hash128 content{};

        bool operator==(const Told&) const = default;
    };

    /// So many files that a client asked about and did not open are looked at again, those of them
    /// that it asked about last: nothing says when it shows one no longer, and each is read for it.
    static constexpr std::size_t most_unopened = 16;

    /// Publishes `view`, and returns what it told of an index that was not complete:
    /// called again with that as `before` once one has become so. nullopt: all there was.
    /// `stop` fires when the publisher is being destroyed: give up any wait. Must not
    /// throw: every document of the session is published from the one thread.
    using Publish = std::function<std::optional<Told>(const DocView& view, const Told* before,
                                                      const std::stop_token& stop)>;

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

    /// How often something happened after which an index may say something else: it became
    /// complete, or a document was saved. For `told`, taken before the index is asked.
    std::uint64_t events() const;

    /// The client asked for `view` itself, and `told` is what the index had to say: `publish` is
    /// called with that once there may be more, which is at once when one of the `events` came
    /// since `seen`: nobody else looks for the sake of that one again. Of a file that it did not
    /// open, whose `view` has no version, only the URI of that is looked at.
    void told(ViewPtr view, Told told, std::uint64_t seen);

    /// A document was saved, which others may have waited for too: after the delay `publish` is
    /// called for each that its client was `told` of.
    void look_again();

    /// The client asks for all of them again.
    void forget_all();

    /// To be called from any thread, also when the publisher is gone, when an index has
    /// become complete.
    std::function<void()> index_completed() const;

private:
    struct Pending {
        ViewPtr view;
        std::chrono::steady_clock::time_point due;
        std::optional<Told> before;
    };

    /// What wakes the owner; it outlives the publisher in `index_completed`.
    struct Wake {
        std::mutex mutex; // guards all that is pending or owed too
        std::condition_variable_any changed;
        std::uint64_t generation = 0; // bumped by every schedule and event
        std::uint64_t events = 0;
        std::chrono::steady_clock::time_point due; // when to look for the sake of the last save
    };

    void run(const std::stop_token& stop);
    /// Under the lock.
    void drop(const std::string& uri);

    const core::Clock& clock_;
    std::chrono::milliseconds delay_;
    Publish publish_;
    const std::shared_ptr<Wake> wake_ = std::make_shared<Wake>();
    std::map<std::string, Pending, std::less<>> pending_;
    /// Told while an index was not complete.
    std::map<std::string, Pending, std::less<>> owed_;
    /// The URIs among those that the client did not open, the one it asked about last behind.
    std::vector<std::string> unopened_;
    /// The URI that `publish_` has just now; nullopt as soon as it is forgotten.
    std::optional<std::string> publishing_;
    std::uint64_t events_ = 0;      // up to where `owed_` was looked at again
    core::BackgroundPool owner_{1}; // last: stopped and joined first
    core::TaskHandle task_;
};

/// What the index knows of a document: `found`, and whether that is of a complete index, or there
/// is none to wait for.
struct FromIndex {
    std::vector<IndexDiagnostic> found;
    bool whole = true;
};

FromIndex from_index(Service& service, const DocView& view, const std::stop_token& stop);

/// One step of finding a document's diagnostics. A step that fails is logged and costs what it was
/// to find: what the others found is told, and so is every document after this one.
void attempt(const Service& service, const DocView& view, const std::stop_token& stop,
             const std::function<void()>& work);

/// `textDocument/diagnostic`: what a push would say, for a client that asks itself.
void register_diagnostics(Service& service, rpc::Dispatcher& dispatcher,
                          DiagnosticsPublisher& publisher);
void advertise_diagnostics(rpc::MutDoc& out, rpc::MutVal capabilities);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_DIAGNOSTICS_HPP
