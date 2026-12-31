// One workspace inside a process that may host many (ADR 0015): its own
// thread, its own background pool, its own index — all three only while it
// is loaded. A cold or evicted host holds no thread: the first posted task
// starts one, and it exits once the workspace is unloaded and nothing is
// queued (docs/engine/daemon.md, "Resource footprint"). Nothing here is shared with
// another workspace: a pathological repo holds no lock that another one needs.
//
// The host thread is the WorkspaceIndex's one owner thread. Requests post
// tasks to it and wait (interactive workers block, the host never does on
// them); between tasks it pumps watcher events and integrates pending files
// in priority-ordered chunks that grow geometrically, so a new request waits
// for at most one chunk.
//
// A request answers from the disk as it was when it was asked: the watcher's
// events are taken in first, however long their debounce still had to run. So the
// debounce only decides how often the background works, never what is answered.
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
#include "engine/session/change_log.hpp"
#include "engine/session/demand.hpp"
#include "engine/session/index_slots.hpp"
#include "engine/session/workspace_languages.hpp"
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
#include <source_location>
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
    /// The official languages, which what a workspace's ulsp.lock installs
    /// extends (WorkspaceLanguages). Null: LanguageRegistry::builtin(), built
    /// by the first workspace that loads (`languages`): a process that only
    /// hosts cold workspaces never needs it.
    const analysis::parse::LanguageRegistry* registry = nullptr;
    /// Where installed plugins are read from. Empty: cache::plugin_store(cache_env).
    std::filesystem::path plugin_store;
    const core::Clock* clock = nullptr;
    /// Null: nothing is logged.
    core::Logger* log = nullptr;
    cache::CacheEnv cache_env;
    workspace::GitEnv git_env;
    /// Threads for bulk indexing, at background priority; 0:
    /// core::default_thread_count(). As many run what a request waits for.
    std::size_t threads = 0;
    /// Null: the platform's native watcher. Tests inject a scripted or a null one.
    std::function<std::unique_ptr<watch::Watcher>(const std::filesystem::path&)> watcher;
    /// Test seam: called by the destructor once it asked the host thread to
    /// stop, before it waits for it. Empty in production.
    std::function<void()> stop_requested;
    /// Test seam: runs in each extraction job before its file is parsed
    /// (indexer::IndexOptions::extract_fault). Empty in production.
    indexer::ExtractFault extract_fault;
    /// Test seam: runs before each step of writing a checkpoint
    /// (cache::write_checkpoint). Empty in production.
    cache::FaultHook checkpoint_fault;
    DemandLimits demand;
    /// The host's idle wake-up: watcher pump, reader checks.
    std::chrono::milliseconds tick{100};
    /// How long nobody asks for anything and nothing is indexed before the pools' threads end. Not
    /// at the next tick: between two saves of an agent there are many, and each thread that ends
    /// leaves the pages it shared with others' blocks behind (docs/engine/concurrency.md).
    std::chrono::milliseconds rest_after{10'000};
    std::size_t first_chunk = 64;
    std::size_t max_chunk = 2048;
    /// At most this many pending files: a request integrates them all, no scan.
    /// More is bulk work, which takes a slot.
    std::size_t integrate_all_below = indexer::WorkspaceIndex::bulk_batch;
    /// Shared by the hosts of one registry. Null: a host with slots of its own.
    std::shared_ptr<IndexSlots> slots;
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

/// The official languages a host with `options` builds on: the registry it
/// names, else the builtin one, built now if this is its first use in the
/// process. Loads no plugin: that is each language's own first use. Thread-safe.
const analysis::parse::LanguageRegistry& languages(const HostOptions& options);

/// LanguageRegistry::drop_queries for those languages (a process going to rest).
/// A builtin registry nothing has used yet stays unbuilt. Thread-safe.
void drop_queries(const HostOptions& options) noexcept;

/// What the published snapshot does not hold yet, and what keeps it.
struct Backlog {
    static constexpr std::size_t listed = 10;

    /// What the host is at: "indexing 3 files". Empty: nothing is behind.
    std::string doing;
    /// The first `listed` files known changed on disk and not integrated; the
    /// snapshot's `status().pending` counts them all.
    std::vector<std::string> files;
};

/// What a request answers from. `snapshot` is null only when the workspace
/// never finished loading before the deadline.
struct Answerable {
    indexer::SnapshotPtr snapshot;
    /// The deadline passed before the work was done: the snapshot is the latest published
    /// one. Work done by the time it is looked at is an answer however late that look is:
    /// the deadline bounds the waiting, and a complete answer is never thrown away.
    bool timed_out = false;
    /// Why, when `timed_out`. A request cut before the host had read the disk for it
    /// has a snapshot that is not `reconciled`: nobody knows yet what changed.
    Backlog backlog;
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

    /// This workspace's languages now: the official ones and what its ulsp.lock
    /// installs, as it reads on disk at this call (WorkspaceLanguages::current:
    /// the seam the index follows too). Any thread; throws when the installed
    /// plugins do not load, naming the fix.
    std::shared_ptr<const analysis::parse::LanguageRegistry> languages();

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

    /// Integrates everything pending (`timed_out` when `deadline` passes first), with
    /// what changed where the watcher has no watch. Throws the ConfigError of an
    /// `ulsp.toml` that is broken now: what it asks for is not in force.
    Answerable settle(const std::stop_token& stop, std::chrono::milliseconds deadline);

    /// Starts loading without waiting (an editor opened this folder); the
    /// background integrates the rest. A failure shows in `status().problem`.
    void load();

    /// A client is working here without waiting for an answer (it opened or edited a
    /// document): a use, which starts the reload of an evicted workspace, and a load
    /// anew when the last one failed.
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

    /// Runs `*then` on the host thread whenever the index has become complete, or is found so
    /// again after an answer that was cut short, for as long as the caller keeps it. One call
    /// may still be under way when it lets go, so `*then` owns what it uses; it is quick, and
    /// does not throw.
    using Listener = std::function<void()>;
    void when_complete(const std::shared_ptr<const Listener>& then);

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

    /// The turn to write files here: one call at a time, over all sessions.
    IndexSlots& writers() noexcept { return writers_; }

    void attach() noexcept;
    void detach() noexcept;

    std::size_t sessions() const noexcept { return sessions_.load(); }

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

    /// What it holds: the index (estimate_bytes) and the syntax trees kept with it.
    std::uint64_t memory_bytes() const;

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

    /// Marks a client's use now.
    void touch() noexcept;

private:
    struct Loaded;
    using Task = std::function<void(const std::stop_token& stop)>;

    template <class F>
    auto post(F fn) -> std::future<decltype(fn(std::declval<const std::stop_token&>()))>;

    /// Set by the host thread once it has taken in, for one request, what changed on disk.
    using Looked = std::shared_ptr<std::atomic<bool>>;

    Answerable wait(std::future<indexer::SnapshotPtr> done, const std::stop_token& stop,
                    std::chrono::milliseconds deadline, const Looked& looked) const;
    /// The answer of a request whose time is up.
    Answerable cut_short(bool looked) const;

    /// What one host task of a `settle` left to do.
    struct SettleStep {
        /// Null: not done, ask for the next step.
        indexer::SnapshotPtr snapshot;
        /// The rest is bulk work, and no slot is held for it here.
        bool needs_slot = false;
    };

    /// Counts one `settle` as under way for its lifetime.
    class SettleSpan {
    public:
        explicit SettleSpan(std::atomic<std::size_t>& settling) : settling_(settling) {
            settling_.fetch_add(1);
        }

        ~SettleSpan() { settling_.fetch_sub(1); }

        SettleSpan(const SettleSpan&) = delete;
        SettleSpan& operator=(const SettleSpan&) = delete;
        SettleSpan(SettleSpan&&) = delete;
        SettleSpan& operator=(SettleSpan&&) = delete;

    private:
        std::atomic<std::size_t>& settling_;
    };

    void run(const std::stop_token& stop);
    /// One unit of background work; false when there was none.
    bool background_step();
    void ensure_loaded();
    /// Reopens the index with the new languages when ulsp.lock changed; when
    /// they do not load, unloads and throws: no answer from the old ones.
    void follow_lockfile();
    void open_index();
    /// Queues an unload that happens if `still` holds when its turn comes.
    std::future<void> post_eviction(std::function<bool(const WorkspaceHost&)> still);
    /// Writes the cache anew once it was deleted, or follows who was there first.
    void keep_cache();
    /// The checkpoint that is due, or the end of one. One that fails stops nothing here: it is
    /// told, and tried again without a request, which may never come.
    void tend_cache();
    /// Drops the index, checkpointed first when this process writes.
    void close_index();
    void unload();
    /// Ends the threads that both pools no longer need. At each tick once it was quiet for
    /// `rest_after`, so none has to come at the right moment.
    void rest_pools();
    /// Has the threads of both pools, and this one, give back the heap that replaced
    /// versions held, once enough were. Between requests, after `publish_status` let the
    /// version before go.
    void return_memory();
    /// Integrates everything pending, or one chunk of it while that is bulk work:
    /// with the caller's slot or the background's, else not at all. Done only when
    /// nothing is pending afterwards. `first` takes in what changed on disk.
    SettleStep settle_step(bool first, bool has_slot, const Looked& looked);
    /// Takes in what changed on disk, and publishes how much of it is not indexed yet:
    /// what an answer cut short from here on says. `unwatched`: how many directories
    /// without a watch it looks at on the way.
    void catch_up(const Looked& looked, std::size_t unwatched = 0);
    /// Tells who is cut short meanwhile what the host is at.
    void doing(std::string what);
    /// The background may integrate one more chunk of `pending` files: it holds a
    /// slot, got one, or needs none.
    bool may_index(std::size_t pending);
    indexer::SnapshotPtr demand(const Demand& demand, const std::stop_token& stop,
                                const Looked& looked);
    indexer::SnapshotPtr integrate_for(const Demand& demand, const std::stop_token& stop);
    const std::vector<std::string>& live_paths();
    void publish_status(std::string problem = {});

    /// Logs that the index is whole, and later that it caught up with much, with what that took.
    /// A save is no news.
    void log_progress(const HostStatus& next, std::size_t symbols);
    void estimate_memory(const indexer::IndexSnapshot& snap);
    /// The loaded workspace's health now; host thread only.
    WatchHealth watch_health() const;
    /// Why its settings are not those on disk, "" when they are; host thread only.
    std::string config_problem() const;
    void log(core::LogLevel level, const std::string& message,
             std::source_location at = std::source_location::current()) const;

    const std::filesystem::path root_;
    const HostOptions options_;
    const std::filesystem::path cache_dir_;
    WorkspaceLanguages languages_;

    std::atomic<HostState> state_{HostState::cold};
    /// The last load failed, and `wake` has asked for no other since.
    std::atomic<bool> load_failed_{false};
    std::atomic<std::size_t> sessions_{0};
    std::atomic<std::uint64_t> memory_{0};
    std::atomic<std::uint64_t> unloads_{0};
    /// Calls of `wake`: an eviction that finds more than when it was asked for
    /// has unloaded a workspace someone works in.
    std::atomic<std::uint64_t> wakes_{0};
    /// Calls of `settle` under way: they drive the bulk work, not the background.
    std::atomic<std::size_t> settling_{0};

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

    IndexSlots writers_{1};
    std::mutex audit_mutex_;
    std::unique_ptr<core::Logger> audit_log_; // opened on the first write-tool call

    mutable std::mutex status_mutex_;
    HostStatus status_;
    indexer::SnapshotPtr latest_;
    Backlog backlog_;
    std::vector<std::weak_ptr<const Listener>> listeners_;
    /// An answer was cut short since they were last told.
    mutable std::atomic<bool> cut_since_{false};
    ChangeLog changes_;

    mutable std::mutex queue_mutex_;
    std::condition_variable_any queue_cv_;
    std::deque<Task> queue_;
    /// The host thread is running `run` (guarded by queue_mutex_).
    bool running_ = false;

    // Host-thread state.
    std::stop_token stop_; // the host thread's own: this host is being destroyed
    std::unique_ptr<Loaded> loaded_;
    /// The background's, held from chunk to chunk. The host thread never waits for
    /// one: a `settle` does that on its client's thread and keeps the slot there.
    std::optional<IndexSlots::Slot> slot_;
    /// What the bulk work takes next; its focus is what the last request was about.
    BulkOrder order_;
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
