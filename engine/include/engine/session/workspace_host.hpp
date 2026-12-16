// One workspace inside a process that may host many (ADR 0015): its own
// thread, its own background pool, its own index — all three only while it
// is loaded. A cold or evicted host holds no thread: the first posted task
// starts one, and it exits once the workspace is unloaded and nothing is
// queued (docs/engine/daemon.md, "Resource footprint"). Nothing here is shared with
// another workspace, so a pathological repo cannot hold a lock another one
// needs.
//
// The host thread is the WorkspaceIndex's one owner thread. Requests post
// tasks to it and wait (interactive workers block, the host never does on
// them); between tasks it pumps watcher events and integrates pending files
// in priority-ordered chunks that grow geometrically, so a new request waits
// for at most one chunk.
//
// Loading is lazy: nothing is read until the first request. A cold workspace
// answers before it is fully indexed — `prepare` integrates the files the
// request needs first (demand.hpp) and every answer's snapshot carries the
// files still pending.
//
// Cross-process (cache_writer.hpp): the host that holds `writer.lock` is the
// cache's writer; any other is a reader that never writes, integrates only
// what its own requests need, reloads when the writer publishes a new
// checkpoint, and takes over when the lock comes free.
#ifndef ULSP_ENGINE_SESSION_WORKSPACE_HOST_HPP
#define ULSP_ENGINE_SESSION_WORKSPACE_HOST_HPP

#include "analysis/parse/language_registry.hpp"
#include "engine/cache/location.hpp"
#include "engine/core/clock.hpp"
#include "engine/core/log.hpp"
#include "engine/index/workspace_index.hpp"
#include "engine/plugin/registry.hpp"
#include "engine/session/change_log.hpp"
#include "engine/session/demand.hpp"
#include "engine/workspace/gitignore.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace ulsp::session {

enum class HostState : std::uint8_t { cold, indexing, warm, evicted };

std::string_view to_string(HostState state) noexcept;

enum class CacheRole : std::uint8_t { none, writer, reader };

std::string_view to_string(CacheRole role) noexcept;

struct HostOptions {
    /// Null: this workspace's own registry (`languages_for`), built from its
    /// official plugins plus the ones pinned in its ulsp.lock. An injected
    /// registry keeps the old behaviour of using builtin() and is what the
    /// metadata-only tests and CLI callers pass.
    const analysis::parse::LanguageRegistry* registry = nullptr;
    const core::Clock* clock = nullptr;
    /// Null: nothing is logged.
    core::Logger* log = nullptr;
    cache::CacheEnv cache_env;
    workspace::GitEnv git_env;
    /// Background pool threads; 0: core::default_thread_count().
    std::size_t threads = 0;
    /// Null: the platform's native watcher. Tests inject a scripted or a null one.
    std::function<std::unique_ptr<watch::Watcher>(const std::filesystem::path&)> watcher;
    /// Test seam: called by the destructor once it asked the host thread to
    /// stop, before it waits for it. Empty in production.
    std::function<void()> stop_requested;
    DemandLimits demand;
    /// The host's idle wake-up: watcher pump, reader checks.
    std::chrono::milliseconds tick{100};
    std::size_t first_chunk = 64;
    std::size_t max_chunk = 2048;
    /// At most this many pending files: a request integrates them all, no scan.
    std::size_t integrate_all_below = 256;
};

/// What the file watch and the walk could not do for a workspace
/// (workspace::WorkspaceStatus, as `status` prints it). All empty until it loads.
struct WatchHealth {
    static constexpr std::size_t listed = 10;

    bool degraded = false;
    /// Why, and what to change: "" while healthy.
    std::string reason;
    std::size_t too_large = 0;
    std::size_t binary = 0;
    /// The first `listed` skipped files in path order, each with its reason.
    std::vector<std::pair<std::string, std::string>> skipped;
    std::size_t symlinks_skipped = 0;
    std::size_t unreadable = 0;

    friend bool operator==(const WatchHealth&, const WatchHealth&) = default;
};

/// Null (a workspace not walked yet): healthy and empty.
WatchHealth watch_health_of(const workspace::Workspace* ws);

struct HostStatus {
    std::string root;
    std::string cache_dir;
    HostState state = HostState::cold;
    CacheRole role = CacheRole::none;
    std::size_t files_done = 0;
    std::size_t files_pending = 0;
    std::uint64_t memory_bytes = 0;
    std::size_t sessions = 0;
    std::uint64_t epoch = 0;
    bool complete = false;
    std::chrono::steady_clock::time_point last_used;
    /// Reloads of a newer checkpoint, and takeovers, as a reader.
    std::uint64_t reloads = 0;
    /// The last load or indexing failure, "" when none.
    std::string problem;
    WatchHealth watch;
};

/// The languages a host with `options` parses: the registry it names, else the
/// builtin one, built now if this is its first use in the process. Loads no
/// plugin: that is each language's own first use. Thread-safe.
const analysis::parse::LanguageRegistry& languages(const HostOptions& options);

/// LanguageRegistry::drop_queries for those languages (a process going to rest).
/// A builtin registry nothing has used yet stays unbuilt. Thread-safe.
void drop_queries(const HostOptions& options) noexcept;

/// The per-workspace language registry: official plugins plus the ones pinned
/// by `<root>/ulsp.lock` in `store` (`cache_base(cache_env)/plugins`). Detection,
/// tier and held languages come from exactly the set this workspace serves.
/// The registry is owned by the session layer and lives for the process.
/// Throws ConfigError / PluginError naming the offending plugin at first use.
const analysis::parse::LanguageRegistry& languages_for(const std::filesystem::path& root,
                                                       const std::filesystem::path& store);

/// The installed plugin in `store` that serves `id` in this workspace;
/// nullopt when the id is not one of its plugin languages.
std::optional<plugin::LanguageMatch> plugin_for_language(const std::filesystem::path& root,
                                                         const std::filesystem::path& store,
                                                         std::string_view id);

/// What a request answers from. `snapshot` is null only when the workspace
/// never finished loading before the deadline.
struct Answerable {
    indexer::SnapshotPtr snapshot;
    /// The deadline passed first: the snapshot is the latest published one.
    bool timed_out = false;
};

class WorkspaceHost {
public:
    /// `root` must be canonical (the registry's key). Starts nothing and
    /// reads nothing yet.
    WorkspaceHost(std::filesystem::path root, HostOptions options);
    /// Stops the thread: a load or an integration in flight is abandoned, its
    /// files left pending; the index checkpoints (if this host writes) and is dropped.
    ~WorkspaceHost();
    WorkspaceHost(const WorkspaceHost&) = delete;
    WorkspaceHost& operator=(const WorkspaceHost&) = delete;
    WorkspaceHost(WorkspaceHost&&) = delete;
    WorkspaceHost& operator=(WorkspaceHost&&) = delete;

    const std::filesystem::path& root() const noexcept { return root_; }

    /// Loads if needed, integrates the files `demand` needs, and returns the
    /// snapshot to answer from — or the latest one when `deadline` passes
    /// first. Throws Cancelled when `stop` fires, the load's error when the
    /// workspace cannot be opened.
    Answerable prepare(const Demand& demand, const std::stop_token& stop,
                       std::chrono::milliseconds deadline);

    /// `prepare` for what no client asked of this workspace (a federated question,
    /// diagnostics): not a use, and answered only while it is loaded, or once a
    /// load already queued is done (else a null snapshot).
    Answerable prepare_if_loaded(const Demand& demand, const std::stop_token& stop,
                                 std::chrono::milliseconds deadline);

    /// Integrates everything pending (`timed_out` when `deadline` passes first).
    Answerable settle(const std::stop_token& stop, std::chrono::milliseconds deadline);

    /// Starts loading without waiting (an editor opened this folder); the
    /// background integrates the rest. A failure shows in `status().problem`.
    void load();

    /// A client is working here without asking anything (it opened or edited a
    /// document): a use, which starts the reload of an evicted workspace.
    void wake();

    /// Integrates what changed on disk, if loaded: a hint that something did,
    /// not a use. Returns at once.
    void integrate_disk();

    /// A client opened / closed `path` (workspace-relative): the index
    /// supersedes in-flight background work on it. Remembered across an
    /// eviction; not a use.
    void set_interactive(const std::string& path, bool interactive);

    /// Checkpoints (when writing) and drops the heap state. The future is
    /// ready once done; a later request reloads from the cache.
    std::future<void> evict();

    /// `evict`, called off when the workspace was used after `seen` (its
    /// `last_used()` when the caller decided): a request racing the decision wins.
    std::future<void> evict_unless_used_since(std::chrono::steady_clock::time_point seen);

    HostStatus status() const;

    /// The newest published snapshot; null before the first load and after eviction.
    indexer::SnapshotPtr latest() const;

    /// Per-definition changes between recent epochs (`changes_since`).
    const ChangeLog& changes() const noexcept { return changes_; }

    /// "native", or "injected" (HostOptions::watcher); for `status`.
    std::string_view watch_kind() const noexcept {
        return options_.watcher ? "injected" : "native";
    }

    /// Appends one audit line (the MCP write tools) to the cache directory's log.
    void audit(const std::string& line);

    void attach() noexcept;
    void detach() noexcept;

    std::size_t sessions() const noexcept { return sessions_.load(); }

    /// A request is waiting for this cold host to load. Set before the request
    /// is posted; `run` clears it once the host is loaded. Read by the registry
    /// to order admissions to its cold-index cap.
    bool waiting_request() const noexcept { return waiting_request_.load(); }

    void set_waiting_request(bool waiting) noexcept { waiting_request_.store(waiting); }

    /// Gate on starting a host thread. The registry installs one to cap cold
    /// indexes; a request that arrives before its slot is free retries later.
    /// Only the daemon sets it, so non-daemon callers are unaffected.
    using Admission = std::function<bool()>;

    void set_cold_admission(Admission admission) {
        const std::scoped_lock lock(queue_mutex_);
        cold_admission_ = std::move(admission);
    }

    /// A host thread exists (running, or exited and not yet joined by `reap`).
    bool has_thread() const;

    /// Joins the host thread if it exited by itself. `wait`: first waits for
    /// it to exit, unless the workspace is loaded again meanwhile.
    void reap(bool wait);

    /// When the last session left (meaningful while `sessions() == 0`).
    std::chrono::steady_clock::time_point detached_at() const noexcept;

    /// Holds heap state: indexing or warm.
    bool loaded() const noexcept {
        const HostState s = state();
        return s == HostState::indexing || s == HostState::warm;
    }

    HostState state() const noexcept { return state_.load(); }

    std::uint64_t memory_bytes() const noexcept { return memory_.load(); }

    /// Times this host dropped its heap state.
    std::uint64_t unloads() const noexcept { return unloads_.load(); }

    /// Background integrations begun and finished since load: one was in
    /// flight during an interval iff `begun` at its end exceeds `finished`
    /// at its start (what isolation tests measure against).
    struct Integrations {
        std::uint64_t begun = 0;
        std::uint64_t finished = 0;
    };

    Integrations integrations() const noexcept {
        return {integrations_begun_.load(), integrations_finished_.load()};
    }

    /// When a client request last began or finished here (or a session attached).
    std::chrono::steady_clock::time_point last_used() const noexcept;

    /// When a client request (prepare/settle) last began or finished. Different from
    /// last_used() which includes session attach/detach; see ADR 0020.
    std::chrono::steady_clock::time_point last_interaction() const noexcept;

    /// Marks a client's use now (session attach/detach).
    void touch() noexcept;

    /// Marks a client request now (prepare/settle). Updates last_interaction_ns_.
    void interact() noexcept;

private:
    struct Loaded;
    using Task = std::function<void(const std::stop_token& stop)>;

    template <class F>
    auto post(F fn) -> std::future<decltype(fn(std::declval<const std::stop_token&>()))>;
    Answerable wait(std::future<indexer::SnapshotPtr> done, const std::stop_token& stop,
                    std::chrono::milliseconds deadline) const;
    void run(const std::stop_token& stop);
    /// One unit of background work; false when there was none.
    bool background_step();
    void ensure_loaded();
    void open_index();
    /// Queues an unload that happens if `still` holds when its turn comes.
    std::future<void> post_eviction(std::function<bool(const WorkspaceHost&)> still);
    /// Drops the index, checkpointed first when this process writes.
    void close_index();
    void unload();
    indexer::SnapshotPtr settle_now();
    indexer::SnapshotPtr demand(const Demand& demand, const std::stop_token& stop);
    const std::vector<std::string>& live_paths();
    void publish_status(std::string problem = {});
    /// The loaded workspace's health now; host thread only.
    WatchHealth watch_health() const;
    void log(core::LogLevel level, const std::string& message) const;

    const std::filesystem::path root_;
    const HostOptions options_;
    const std::filesystem::path cache_dir_;

    std::atomic<HostState> state_{HostState::cold};
    std::atomic<std::size_t> sessions_{0};
    std::atomic<std::uint64_t> memory_{0};
    std::atomic<std::uint64_t> unloads_{0};
    /// Calls of `wake`: an eviction that finds more than when it was asked for
    /// has unloaded a workspace someone works in.
    std::atomic<std::uint64_t> wakes_{0};
    // Resolved on first index open, not at construction: a cold workspace
    // runs no plugin Lua until it is actually opened.
    mutable std::once_flag plugin_lookup_;
    mutable const analysis::parse::LanguageRegistry* per_workspace_languages_ = nullptr;
    std::atomic<bool> waiting_request_{false};
    Admission cold_admission_;
    /// When a client request last began or finished (prepare/settle).
    std::atomic<std::int64_t> last_interaction_ns_{0};

    /// Counts one background integration as begun for its lifetime.
    class IntegrationSpan {
    public:
        IntegrationSpan(std::atomic<std::uint64_t>& begun, std::atomic<std::uint64_t>& finished)
            : finished_(finished) {
            begun.fetch_add(1);
        }

        ~IntegrationSpan() { finished_.fetch_add(1); }

        IntegrationSpan(const IntegrationSpan&) = delete;
        IntegrationSpan& operator=(const IntegrationSpan&) = delete;
        IntegrationSpan(IntegrationSpan&&) = delete;
        IntegrationSpan& operator=(IntegrationSpan&&) = delete;

    private:
        std::atomic<std::uint64_t>& finished_;
    };

    std::atomic<std::uint64_t> integrations_begun_{0};
    std::atomic<std::uint64_t> integrations_finished_{0};
    std::atomic<std::int64_t> last_used_ns_{0};
    std::atomic<std::int64_t> detached_ns_{0};

    std::mutex audit_mutex_;
    std::unique_ptr<core::Logger> audit_log_; // opened on the first write-tool call

    mutable std::mutex status_mutex_;
    HostStatus status_;
    indexer::SnapshotPtr latest_;
    ChangeLog changes_;

    mutable std::mutex queue_mutex_;
    std::condition_variable_any queue_cv_;
    std::deque<Task> queue_;
    /// The host thread is running `run` (guarded by queue_mutex_).
    bool running_ = false;

    // Host-thread state.
    std::stop_token stop_; // the host thread's own: this host is being destroyed
    std::unique_ptr<Loaded> loaded_;
    PathSet focus_;
    /// The files clients have open: told to every index this host opens.
    PathSet interactive_;
    /// The lowest epoch the next index may start from (IndexOptions::min_epoch).
    std::uint64_t min_epoch_ = 0;
    std::size_t chunk_ = 0;
    bool background_failed_ = false;
    /// The degraded reason already logged: one warning per reason, not per tick.
    std::string logged_watch_reason_;

    std::jthread
        thread_; // last: stopped and joined before the state above dies; guarded by queue_mutex_
};

} // namespace ulsp::session

#endif // ULSP_ENGINE_SESSION_WORKSPACE_HOST_HPP
