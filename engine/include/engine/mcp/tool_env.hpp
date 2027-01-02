// What one tool answer runs against: a snapshot, the workspace root, the
// size tier, a deadline, and — over MCP — the session's memory (dedup of
// source already sent, focus history for map personalisation). The CLI
// builds the same ToolEnv without a session, so `ulsp explore` and the MCP
// `explore` are one code path.
#ifndef ULSP_ENGINE_MCP_TOOL_ENV_HPP
#define ULSP_ENGINE_MCP_TOOL_ENV_HPP

#include "engine/core/clock.hpp"
#include "engine/core/hash.hpp"
#include "engine/core/thread_pool.hpp"
#include "engine/index/disk_looks.hpp"
#include "engine/index/index_snapshot.hpp"
#include "engine/index/scan_progress.hpp"
#include "engine/render/budget.hpp"
#include "engine/render/text_frame.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <set>
#include <stop_token>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace ulsp::session {
class WorkspaceHost;
} // namespace ulsp::session

namespace ulsp::mcp {

/// Default tool deadline: under dz's 10 s call timeout (dz contract #10).
inline constexpr std::chrono::milliseconds default_deadline{8000};

/// When an answer must be returned, partial or not. Also fires on cancellation.
class Deadline {
public:
    Deadline(const core::Clock& clock, std::chrono::milliseconds budget, std::stop_token stop = {})
        : clock_(&clock), at_(clock.now() + budget), stop_(std::move(stop)) {}

    bool passed() const noexcept { return stop_.stop_requested() || clock_->now() >= at_; }

    /// How long there is to wait for something else; zero once passed.
    std::chrono::milliseconds left() const noexcept {
        return passed() ? std::chrono::milliseconds{0}
                        : std::chrono::ceil<std::chrono::milliseconds>(at_ - clock_->now());
    }

    /// For a step that others follow: it passes once half of the time that is left now has gone.
    Deadline half() const { return {*clock_, left() / 2, stop_}; }

    const std::stop_token& stop() const noexcept { return stop_; }

private:
    const core::Clock* clock_;
    std::chrono::steady_clock::time_point at_;
    std::stop_token stop_;
};

/// One MCP connection's memory. Tool calls run concurrently on interactive
/// workers, so it locks; every critical section is a set or vector update.
class SessionState {
public:
    /// `resumed`: the session began at another daemon, whose answers this one does not know.
    explicit SessionState(bool resumed = false) : resumed_(resumed) {}

    /// Whether all of the source `key` names was in an answer to this session.
    bool sent(const std::string& key) const;
    /// Records the sources that `answer`, as it goes out, holds whole.
    void note_sent(const std::vector<render::ShownSource>& sources, std::string_view answer);

    /// `epoch` of the workspace `root` goes out with an answer to this session.
    void note_epoch(const std::filesystem::path& root, std::uint64_t epoch);
    /// Whether `epoch` can be this process's own, as the client has it. A daemon that was
    /// killed takes the epochs since its last checkpoint with it, and the next one gives
    /// their numbers to other changes: compared with those, what changed would read as nothing.
    bool knows_epoch(const std::filesystem::path& root, std::uint64_t epoch) const;

    /// Paths and handles the session asked about, newest last (bounded).
    void note_focus(const std::vector<std::string>& items);
    std::vector<std::string> focus() const;

    /// Keeps that an answer to `call` showed the edits `shown`; both are hashes. For as long as the
    /// session, 32 bytes each: a call whose preview was forgotten would pass for one that had none,
    /// which writes what it finds.
    void note_preview(core::Hash128 call, core::Hash128 shown);

    /// What this session was shown of a call that is about to write.
    enum class Preview : std::uint8_t {
        none,    // nothing
        same,    // what it writes
        other,   // something else
        unknown, // the daemon that may have shown it is gone
    };
    Preview preview_of(core::Hash128 call, core::Hash128 writes) const;

    /// The definitions that each round of a rename took in, in their order: nodes of one index.
    /// None in the last one: the files that define the name have no more of them.
    using Rounds = std::vector<std::vector<std::uint32_t>>;
    /// What those of `call` had taken in when they were last known to be at their end: the hash of
    /// all that it hangs on. The same call sent again begins with the last round, and needs
    /// nothing of what was read for those before it.
    Rounds rounds_of(core::Hash128 call) const;
    void note_rounds(core::Hash128 call, Rounds rounds);

    /// Whether the edits with this hash (write_plan.cpp) were found to leave their file whole: of a
    /// name in thousands of files that is nearly all the time of a preview, and of the apply after
    /// it again. Noted as each is found, so a call that was given up is not begun anew either.
    bool is_whole(core::Hash128 edits) const;
    void note_whole(core::Hash128 edits);

    /// Whether `call` was not answered yet with how much it is that it asks for. It is now.
    bool tell_first(core::Hash128 call);

    /// Where the last scan for a name stopped: the next call for it goes on from there.
    indexer::ScanProgress& scanned() noexcept { return scanned_; }

private:
    static constexpr std::size_t max_focus = 32;
    static constexpr std::size_t max_rounds = 16; // renames

    static constexpr std::size_t max_whole = std::size_t{1} << 17U;

    struct Any { // part of a hash is one

        std::size_t operator()(core::Hash128 hash) const noexcept {
            return static_cast<std::size_t>(hash.low);
        }
    };

    struct Shown {
        core::Hash128 call;
        core::Hash128 edits;
    };

    const bool resumed_;
    mutable std::mutex mutex_;
    std::set<std::string, std::less<>> sent_;
    std::set<std::pair<std::filesystem::path, std::uint64_t>> epochs_; // resumed: told since
    std::vector<std::string> focus_;
    std::vector<Shown> previews_;                          // one of each call
    std::vector<std::pair<core::Hash128, Rounds>> rounds_; // one of each, the last noted last
    std::unordered_set<core::Hash128, Any> whole_;
    std::unordered_set<core::Hash128, Any> told_; // calls
    indexer::ScanProgress scanned_;
};

struct ToolEnv {
    indexer::SnapshotPtr snap;
    std::filesystem::path root;
    Deadline deadline;
    /// Null outside MCP (the CLI): no dedup, no focus history.
    SessionState* session = nullptr;
    /// The workspace `snap` came from: `settle` and the write tools' audit
    /// line go through it. Null outside MCP (the CLI).
    session::WorkspaceHost* host = nullptr;
    /// The workspace's cache directory: piped-in history lives under it
    /// (index/history.hpp). Empty: no history.
    std::filesystem::path cache_dir;
    /// What the workspace last answered from before this call took in the disk
    /// (`settle` says what changed since). Null: nothing yet, or outside MCP.
    indexer::SnapshotPtr before = nullptr;
    /// `snap` lacks files that are on disk: time ran out first, or they are still being
    /// indexed. What a tool misses may be there; that its answer says so is run_tool's.
    bool cut_short = false;
    /// The call being answered: a `next:` that asks the same again changes only what
    /// it must, so no filter is lost on the way. Empty outside MCP.
    render::Call call = {};
    /// Who watches a long search for names (indexer::NameScan::reading): a person at a terminal.
    std::function<void(std::size_t, std::size_t)> reading = nullptr;
    /// How whoever reads the answer makes a call that its text names.
    render::CallWriter written = render::to_string;
    /// How many threads one answer may use, the one that has to give it among them. 0: as many
    /// as this process may (`threads_to_use`). Asked there and not here: an initializer that can
    /// throw is what GCC 15 takes for a use of `call` before it is made.
    std::size_t threads = 0;
    /// Which files this answer knows to be on disk what was indexed: an answer is made once, and
    /// each file looked at once for it.
    mutable indexer::DiskLooks looks = {};

    std::size_t threads_to_use() const {
        return threads != 0 ? threads : core::default_thread_count();
    }

    render::BudgetTier tier() const noexcept { return render::tier_for(snap->files().size()); }
};

} // namespace ulsp::mcp

#endif // ULSP_ENGINE_MCP_TOOL_ENV_HPP
