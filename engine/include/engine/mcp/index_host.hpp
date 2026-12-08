// The MCP server's index (runner mode, ADR 0013): the workspace the process
// started in, opened from its cache and kept fresh while the session lives.
//
// One owner task (a one-thread BackgroundPool) drives the WorkspaceIndex —
// open, reconcile, then pump the watcher and integrate changes as they land,
// checkpointing now and then — because WorkspaceIndex wants one owner thread
// and an agent's writes arrive with no protocol signal at all
// (docs/engine/filesystem-changes.md). Tool calls on interactive workers only
// read published snapshots; `settle` hands the owner a job and waits for it
// up to a deadline, never longer.
//
// A missing or unusable index is an `IndexUnavailable` the tool answers as
// `isError` with cause and fix (dz contract #3: never success-shaped text).
// Each call re-checks a missing index, so `ulsp init` in another shell is
// picked up without a restart.
#ifndef ULSP_ENGINE_MCP_INDEX_HOST_HPP
#define ULSP_ENGINE_MCP_INDEX_HOST_HPP

#include "engine/cache/location.hpp"
#include "engine/core/clock.hpp"
#include "engine/core/error.hpp"
#include "engine/core/thread_pool.hpp"
#include "engine/index/workspace_index.hpp"

#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

namespace ulsp::mcp {

/// No index to answer from: missing, unusable, or still loading
/// (`retry_after` set). Answered as `isError`.
class IndexUnavailable final : public core::Error {
public:
    IndexUnavailable(std::string problem, std::string fix,
                     std::optional<std::chrono::seconds> retry_after = std::nullopt)
        : core::Error(core::ErrorCode::config, "ulsp index", std::move(problem), std::move(fix)),
          retry_after_(retry_after) {}

    std::optional<std::chrono::seconds> retry_after() const noexcept { return retry_after_; }

private:
    std::optional<std::chrono::seconds> retry_after_;
};

struct IndexHostOptions {
    std::filesystem::path root;
    cache::CacheEnv cache_env;
    const core::Clock* clock = nullptr;
    /// Null: the platform's native watcher.
    std::function<std::unique_ptr<watch::Watcher>(const std::filesystem::path&)> watcher;
    /// How often the owner pumps the watcher when nothing else wakes it.
    std::chrono::milliseconds pump_interval{250};
    /// Extraction workers; 0: core::default_thread_count().
    std::size_t threads = 0;
    /// Build the index when the workspace has none (an editor's LSP session:
    /// nobody ran `ulsp init`). False: a missing index is `IndexUnavailable`.
    bool build_missing = false;
};

struct SettleOutcome {
    /// False: the deadline passed first; the owner keeps settling.
    bool finished = false;
    indexer::SnapshotPtr before;
    indexer::SnapshotPtr after;
    std::size_t changed = 0;
};

class IndexHost {
public:
    /// Starts the owner, which opens the index at once. Throws ConfigError
    /// for a root that is not a directory.
    explicit IndexHost(IndexHostOptions options);
    /// Stops the owner; the index checkpoints on the way out.
    ~IndexHost();
    IndexHost(const IndexHost&) = delete;
    IndexHost& operator=(const IndexHost&) = delete;
    IndexHost(IndexHost&&) = delete;
    IndexHost& operator=(IndexHost&&) = delete;

    /// The newest published snapshot, waiting up to `wait` for the first
    /// one. Throws IndexUnavailable when there is none to give.
    indexer::SnapshotPtr snapshot(std::chrono::milliseconds wait);

    /// Integrates everything pending on disk, waiting up to `timeout`.
    SettleOutcome settle(std::chrono::milliseconds timeout);

    const std::filesystem::path& root() const noexcept { return options_.root; }

    const std::filesystem::path& cache_dir() const noexcept { return cache_dir_; }

    /// "native" or the injected watcher's name; for `status`.
    std::string watch_kind() const { return options_.watcher ? "injected" : "native"; }

    /// Why the index cannot answer ("" while opening or ready).
    std::string problem() const;

    /// Appends one audit line (write tools) to the cache directory's log.
    void audit(const std::string& line);

    /// A client opened / closed `path` (workspace-relative): the owner tells
    /// the index, which supersedes in-flight background work on it.
    void set_interactive(const std::string& path, bool interactive);

private:
    enum class State : std::uint8_t { opening, ready, missing };

    using Job = std::function<void(indexer::WorkspaceIndex&)>;

    void own(const std::stop_token& stop);
    /// Marks the index missing, then waits for a caller to ask again.
    void fail(const std::stop_token& stop, std::string problem, std::string fix);
    std::unique_ptr<indexer::WorkspaceIndex> open();
    void publish(indexer::SnapshotPtr snap);

    IndexHostOptions options_;
    std::filesystem::path cache_dir_;
    std::unique_ptr<core::Logger> log_;
    core::BackgroundPool workers_;

    // Shared with the owner: a queue, a state and the newest snapshot. A
    // mutex because tool calls arrive on any interactive worker and must
    // wait (bounded) for the owner; nothing is held across I/O.
    mutable std::mutex mutex_;
    std::condition_variable_any changed_;
    State state_ = State::opening;
    std::string problem_;
    std::string fix_;
    bool retry_ = false;
    std::deque<Job> jobs_;
    indexer::SnapshotPtr latest_;

    core::BackgroundPool owner_{1}; // last: stopped and joined first
    core::TaskHandle owner_task_;
};

} // namespace ulsp::mcp

#endif // ULSP_ENGINE_MCP_INDEX_HOST_HPP
