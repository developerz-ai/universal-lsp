// The host thread and the work it does: load, unload, demand and background
// indexing. What a client's thread calls is host_requests.cpp and host_state.cpp.
#include "engine/session/workspace_host.hpp"

#include "engine/core/hash.hpp"
#include "engine/core/heap.hpp"
#include "engine/crash/crash.hpp"
#include "engine/session/memory_budget.hpp"
#include "engine/watch/watcher.hpp"
#include "session/host_impl.hpp"
#include "workspace/read_text.hpp"

#include <algorithm>
#include <exception>
#include <utility>

namespace ulsp::session {
namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;

HostOptions checked(HostOptions options) {
    if (options.clock == nullptr || options.first_chunk == 0 ||
        options.max_chunk < options.first_chunk) {
        throw core::InvariantError("session::WorkspaceHost",
                                   "a clock is required; chunks must be 0 < first <= max",
                                   "fill HostOptions before hosting a workspace");
    }
    if (options.slots == nullptr) {
        options.slots = std::make_shared<IndexSlots>();
    }
    return options;
}

} // namespace

WorkspaceHost::WorkspaceHost(fs::path root, HostOptions options)
    : root_(std::move(root)), options_(checked(std::move(options))),
      cache_dir_(cache::cache_dir_for(root_, options_.cache_env)),
      lock_fingerprint_(core::hash64(
          workspace::read_text_if_exists(root_ / "ulsp.lock").value_or(std::string()))) {
    status_.root = root_.string();
    status_.cache_dir = cache_dir_.string();
    touch();
}

WorkspaceHost::~WorkspaceHost() {
    thread_.request_stop();
    if (options_.stop_requested) {
        options_.stop_requested();
    }
    queue_cv_.notify_all();
    if (thread_.joinable()) {
        thread_.join();
    }
}

void WorkspaceHost::reload_lockfile() {
    if (!options_.reload_registry) {
        return;
    }
    const auto text = workspace::read_text_if_exists(root_ / "ulsp.lock");
    const std::string bytes = text.value_or(std::string());
    const std::uint64_t fingerprint = core::hash64(bytes);
    {
        const std::scoped_lock lock(queue_mutex_);
        if (fingerprint == lock_fingerprint_) {
            return;
        }
    }
    // Building loads plugins and compiles Lua: never on the janitor's thread.
    auto registry = options_.reload_registry();
    // Only the host thread owns the index. A task keeps the old registry alive
    // until the index is gone: DocViews hold it themselves. A failed reload
    // leaves both the registry and the index untouched.
    // The lock changed when this reload started: concurrent ticks may have
    // reloaded since, but no one can have built a registry for these bytes.
    (void)post([this, registry = std::move(registry), fingerprint](const std::stop_token& stop) {
        if (stop.stop_requested()) {
            return;
        }
        if (options_.registry == registry) {
            return; // its languages did not change
        }
        {
            // A later tick may have reloaded while this one built: it owns now.
            const std::scoped_lock lock(queue_mutex_);
            if (lock_fingerprint_ != fingerprint) {
                return;
            }
            lock_fingerprint_ = fingerprint;
        }
        if (!loaded()) {
            options_.registry = std::move(registry);
            return; // nothing parsed with the old one; the next load uses the new
        }
        unload(); // checkpoints with the old registry, then drops the index
        options_.registry = std::move(registry);
        ensure_loaded(); // reopen with the new registry, reusing cached facts
        log(core::LogLevel::info, "reloaded ulsp.lock: re-opened the index");
    }).get();
}

bool WorkspaceHost::has_thread() const {
    const std::scoped_lock lock(queue_mutex_);
    return thread_.joinable();
}

void WorkspaceHost::reap(bool wait) {
    std::unique_lock lock(queue_mutex_);
    if (wait) {
        queue_cv_.wait(lock, [this] { return !running_ || loaded(); });
    }
    if (!running_ && thread_.joinable()) {
        thread_.join(); // it returned from run() and takes the lock no more
    }
}

void WorkspaceHost::log(core::LogLevel level, const std::string& message,
                        std::source_location at) const {
    if (options_.log != nullptr && options_.log->enabled(level)) {
        options_.log->log(level, "[" + root_.string() + "] " + message, {}, at);
    }
}

WorkspaceHost::SettleStep WorkspaceHost::settle_step(bool first, bool has_slot) {
    ensure_loaded();
    background_failed_ = false; // a request retries what the background gave up on
    auto& index = *loaded_->index;
    if (first) {
        index.catch_up();
    }
    const auto is_bulk = [&] { return index.pending().size() > options_.integrate_all_below; };
    if (is_bulk()) {
        if (!has_slot && !slot_) {
            publish_status();
            return {nullptr, true};
        }
        index.integrate_first(order_.next(index.pending(), options_.max_chunk));
        if (options_.slots->wanted()) {
            slot_.reset(); // requests take turns, a chunk each
        }
        publish_status();
        return {nullptr, !slot_ && is_bulk()};
    }
    index.integrate_first(PathSet(index.pending()));
    if (!index.pending().empty()) { // changed meanwhile, or a cache was dropped on the way
        publish_status();
        return {nullptr, !slot_ && is_bulk()};
    }
    slot_.reset();
    if (loaded_->role() == CacheRole::writer) {
        index.maybe_checkpoint(); // the cadence, not per settle
    }
    publish_status();
    return {index.snapshot(), false};
}

bool WorkspaceHost::may_index(std::size_t pending) {
    if (!slot_ && pending > options_.integrate_all_below) {
        if (settling_.load() != 0) {
            return false; // a request does it, with a slot of its own
        }
        slot_ = options_.slots->try_take();
        return slot_.has_value();
    }
    return true;
}

void WorkspaceHost::run(const std::stop_token& stop) {
    const crash::ThreadScope thread("workspace host");
    stop_ = stop;
    while (!stop.stop_requested()) {
        Task task;
        {
            std::unique_lock lock(queue_mutex_);
            if (queue_.empty() && !loaded_) {
                running_ = false; // nothing loaded, nothing asked: no thread at rest
                queue_cv_.notify_all();
                return;
            }
            if (queue_.empty()) {
                lock.unlock();
                if (background_step()) {
                    continue; // more may be waiting; requests are checked first
                }
                lock.lock();
                queue_cv_.wait_for(lock, stop, options_.tick, [this] { return !queue_.empty(); });
                if (queue_.empty()) {
                    continue;
                }
            }
            task = std::move(queue_.front());
            queue_.pop_front();
        }
        task(stop);
    }
    // Requests still queued fail as cancelled; then the index checkpoints.
    std::deque<Task> left;
    {
        const std::scoped_lock lock(queue_mutex_);
        left.swap(queue_);
    }
    std::stop_source stopped;
    stopped.request_stop();
    for (Task& task : left) {
        task(stopped.get_token());
    }
    try {
        unload();
    } catch (const std::exception& e) {
        log(core::LogLevel::error, std::string("unloading failed: ") + e.what());
    }
}

void WorkspaceHost::open_index() {
    indexer::IndexOptions o;
    // Owned by the host, not by the index: a swap leaves DocViews with the
    // registry their Language and Tree came from.
    o.registry = language_registry().get();
    o.pool = loaded_->pool.get();
    o.clock = options_.clock;
    o.log = options_.log;
    o.watcher = options_.watcher ? options_.watcher : [](const fs::path& root) {
        return watch::make_native_watcher(root);
    };
    o.git_env = options_.git_env;
    o.cache_dir = cache_dir_;
    o.cache_env = options_.cache_env;
    o.write_cache = loaded_->lock->held();
    o.stop = stop_;
    close_index(); // a reader's index writes nothing on the way out
    o.min_epoch = min_epoch_;
    loaded_->index = std::make_unique<indexer::WorkspaceIndex>(root_, std::move(o));
    loaded_->index->reconcile();
    loaded_->index->load_answers();
    for (const std::string& path : interactive_) {
        loaded_->index->set_interactive(path, true);
    }
    loaded_->live_epoch = ~std::uint64_t{0};
    chunk_ = options_.first_chunk;
    background_failed_ = false;
}

void WorkspaceHost::ensure_loaded() {
    if (loaded_) {
        return;
    }
    if (stop_.stop_requested()) {
        throw core::Cancelled("session::WorkspaceHost", "the workspace is closing",
                              "expected when its process or daemon shuts down");
    }
    try {
        cache::ensure_private_dir(cache_dir_);
        auto loaded = std::make_unique<Loaded>();
        loaded->pool = std::make_unique<core::BackgroundPool>(
            options_.threads != 0 ? options_.threads : core::default_thread_count(),
            core::Priority::background);
        loaded->lock = std::make_unique<CacheWriterLock>(cache_dir_);
        loaded->lock->try_acquire();
        loaded->watch = std::make_unique<CheckpointWatch>(cache_dir_);
        loaded_ = std::move(loaded);
        open_index();
        log(core::LogLevel::info, "loaded as the cache " + std::string(to_string(loaded_->role())));
        publish_status();
    } catch (const std::exception& e) {
        loaded_.reset(); // never half-loaded: `loaded_` promises an index
        publish_status(e.what());
        throw;
    }
}

void WorkspaceHost::close_index() {
    if (!loaded_->index) {
        return;
    }
    auto& index = *loaded_->index;
    try {
        index.checkpoint();
    } catch (const std::exception& e) {
        log(core::LogLevel::error, std::string("checkpoint failed: ") + e.what());
    }
    // Sessions hold this epoch. What the cache did not get is lost with the
    // index: the next one may not give the same number to another state.
    min_epoch_ = index.epoch() + (index.dirty() ? 1 : 0);
    loaded_->index.reset();
}

void WorkspaceHost::unload() {
    if (!loaded_) {
        return;
    }
    close_index();
    loaded_.reset();
    slot_.reset();
    order_.focus({});
    if (sessions() == 0) {
        interactive_.clear(); // a client that died closed nothing
    }
    memory_.store(0);
    changes_.clear();
    {
        const std::scoped_lock lock(status_mutex_);
        state_.store(HostState::evicted); // before the snapshot goes: none means look at the state
        latest_.reset();
        status_.role = CacheRole::none;
    }
    unloads_.fetch_add(1);
    core::release_free_heap(); // its pool's threads are gone: their heaps go back too
    log(core::LogLevel::info, "evicted: heap state dropped, the cache stays");
}

const std::vector<std::string>& WorkspaceHost::live_paths() {
    const auto& index = *loaded_->index;
    const auto* ws = index.workspace();
    const std::uint64_t epoch = ws->epoch().value();
    if (epoch != loaded_->live_epoch) {
        const auto& table = ws->files();
        loaded_->live.clear();
        for (std::uint32_t i = 0; i < table.rows(); ++i) {
            const core::FileId id{i};
            if (table.live(id)) {
                loaded_->live.push_back(table.path(id));
            }
        }
        std::ranges::sort(loaded_->live);
        loaded_->live_epoch = epoch;
    }
    return loaded_->live;
}

indexer::SnapshotPtr WorkspaceHost::demand(const Demand& demand, const std::stop_token& stop) {
    ensure_loaded();
    background_failed_ = false; // a request retries what the background gave up on
    auto& index = *loaded_->index;
    index.catch_up();
    for (;;) {
        const std::uint64_t discards = index.discards();
        auto snapshot = integrate_for(demand, stop);
        if (discards == index.discards()) {
            return snapshot;
        }
        // The cache turned out undecodable on the way: start over, from source.
    }
}

indexer::SnapshotPtr WorkspaceHost::integrate_for(const Demand& demand,
                                                  const std::stop_token& stop) {
    auto& index = *loaded_->index;
    if (index.pending().empty()) {
        return index.snapshot();
    }
    if (index.pending().size() <= options_.integrate_all_below) {
        index.integrate_first(PathSet(index.pending())); // cheaper than choosing
        publish_status();
        return index.snapshot();
    }
    if (demand.empty()) {
        publish_status();
        return index.snapshot();
    }
    const auto integrate = [&](const PathSet& files) {
        PathSet wanted;
        std::ranges::copy_if(files, std::inserter(wanted, wanted.end()),
                             [&](const std::string& p) { return index.pending().contains(p); });
        if (!wanted.empty()) {
            index.integrate_first(wanted);
        }
    };
    // Seeds come from the pending files only: an integrated file already answers
    // through the index, and the content scan shrinks as indexing proceeds.
    const std::vector<std::string> pending(index.pending().begin(), index.pending().end());
    const PathSet seed = select_seed(pending, root_, demand, options_.demand, *loaded_->pool, stop);
    const auto& live = live_paths();
    integrate(seed);
    PathSet all = seed;
    PathSet frontier = seed;
    for (std::uint32_t hop = 0; hop < options_.demand.import_depth && !frontier.empty(); ++hop) {
        const std::size_t room = options_.demand.max_neighbours + seed.size() - all.size();
        if (room == 0) {
            break;
        }
        PathSet next = import_neighbours(live, *index.snapshot(), frontier, room);
        std::erase_if(next, [&](const std::string& p) { return all.contains(p); });
        integrate(next);
        all.insert(next.begin(), next.end());
        frontier = std::move(next);
    }
    order_.focus(std::move(all));
    publish_status();
    return index.snapshot();
}

bool WorkspaceHost::background_step() {
    if (!loaded_ || background_failed_) {
        return false;
    }
    try {
        auto& index = *loaded_->index;
        index.pump_events(0ms);
        if (watch_health() != status().watch) {
            publish_status(); // lost events or a new skip change no file: still news
        }
        if (loaded_->role() == CacheRole::reader) {
            const bool takeover = loaded_->lock->try_acquire();
            if (takeover || loaded_->watch->changed()) {
                log(core::LogLevel::info, takeover ? "the cache writer left: taking over writing"
                                                   : "reloading the writer's new checkpoint");
                try {
                    open_index();
                } catch (...) {
                    unload(); // no index to answer from: the next request loads anew
                    throw;
                }
                ++loaded_->reloads;
                publish_status();
                return true;
            }
            if (index.discards() == 0) {
                return false; // the bulk is the writer's job
            }
            // Its cache was no good to this process: no checkpoint to wait for.
        }
        if (const auto& pending = index.pending(); !pending.empty()) {
            if (!may_index(pending.size())) {
                return false; // enough workspaces index: ask again at the next tick
            }
            const PathSet chunk = order_.next(pending, chunk_);
            // Open through publication, closed on a throw too.
            const IntegrationSpan span(integrations_begun_, integrations_finished_);
            index.integrate_first(chunk);
            chunk_ = std::min(chunk_ * 2, options_.max_chunk);
            if (options_.slots->wanted()) {
                slot_.reset(); // a request waits for its whole index: it goes first
            }
            publish_status();
            return true;
        }
        slot_.reset();
        if (index.maybe_checkpoint()) {
            publish_status();
        }
    } catch (const core::Cancelled&) {
        return false; // this host is being destroyed; its files stay pending
    } catch (const std::exception& e) {
        // One workspace's failure must not end the thread every request to it waits on.
        background_failed_ = true; // until the next request retries
        slot_.reset();
        log(core::LogLevel::error, std::string("background indexing stopped: ") + e.what());
        publish_status(e.what());
    }
    return false;
}

WatchHealth WorkspaceHost::watch_health() const {
    return watch_health_of(loaded_ && loaded_->index ? loaded_->index->workspace() : nullptr);
}

void WorkspaceHost::publish_status(std::string problem) {
    HostStatus next;
    indexer::SnapshotPtr snap;
    if (loaded_ && loaded_->index) {
        const auto& index = *loaded_->index;
        snap = index.snapshot();
        next.files_done = snap->files().size();
        next.files_pending = snap->status().pending;
        next.epoch = index.epoch();
        next.complete = index.complete();
        next.role = loaded_->role();
        next.reloads = loaded_->reloads;
        memory_.store(estimate_bytes(*snap));
        state_.store(next.complete ? HostState::warm : HostState::indexing);
        try {
            changes_.record(snap);
        } catch (const core::Error& e) {
            // The history restarted there. Nothing else here may throw: this runs
            // on the host thread, also to report another failure.
            log(core::LogLevel::warn, std::string("change history restarted: ") + e.what());
        }
    }
    next.watch = watch_health();
    if (next.watch.degraded && next.watch.reason != logged_watch_reason_) {
        logged_watch_reason_ = next.watch.reason;
        log(core::LogLevel::warn,
            "file watching is degraded, the index may lag the disk: " + next.watch.reason);
    }
    const std::scoped_lock lock(status_mutex_);
    next.root = status_.root;
    next.cache_dir = status_.cache_dir;
    next.problem = std::move(problem);
    status_ = std::move(next);
    if (snap) {
        latest_ = std::move(snap);
    }
}

} // namespace ulsp::session
