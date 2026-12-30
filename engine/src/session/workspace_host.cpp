// The host thread and the work it does: load, unload, demand and background
// indexing. What it tells others is host_publish.cpp; what a client's thread
// calls is host_requests.cpp and host_state.cpp.
#include "engine/session/workspace_host.hpp"

#include "engine/core/heap.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/crash/crash.hpp"
#include "engine/watch/watcher.hpp"
#include "session/host_impl.hpp"

#include <algorithm>
#include <exception>
#include <iterator>
#include <utility>

namespace ulsp::session {
namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;

/// Files replaced before the pools' threads are woken to give their heaps back: a
/// millisecond of work for each, against the parse of as many files. What sleeping threads
/// hold for nobody is then at most what so many files take.
constexpr std::uint64_t return_memory_after = 64;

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
      languages_(root_,
                 options_.plugin_store.empty() ? cache::plugin_store(options_.cache_env)
                                               : options_.plugin_store,
                 [this]() -> const analysis::parse::LanguageRegistry& {
                     return session::languages(options_);
                 }) {
    status_.root = core::path_text(root_);
    status_.cache_dir = core::path_text(cache_dir_);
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

WorkspaceHost::SettleStep WorkspaceHost::settle_step(bool first, bool has_slot,
                                                     const Looked& looked) {
    const bool walks = !loaded_; // a load looks everywhere
    ensure_loaded();
    background_failed_ = false; // a request retries what the background gave up on
    if (first) {
        follow_lockfile();
        catch_up(looked, walks ? 0 : loaded_->index->look_at_unwatched());
    }
    auto& index = *loaded_->index;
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
    publish_status();
    if (const auto& refused = index.workspace()->status().config_refused) {
        throw core::ConfigError("session::WorkspaceHost", refused->problem, refused->fix);
    }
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
                    lock.unlock();
                    rest_pools(); // nobody asked for anything a whole tick long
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
    loaded_->languages = languages_.current();
    o.registry = loaded_->languages;
    o.pool = loaded_->pool.get();
    o.bulk_pool = loaded_->bulk_pool.get();
    o.clock = options_.clock;
    o.log = options_.log;
    o.watcher = options_.watcher ? options_.watcher : [](const fs::path& root) {
        return watch::make_native_watcher(root);
    };
    o.git_env = options_.git_env;
    o.extract_fault = options_.extract_fault;
    o.checkpoint_fault = options_.checkpoint_fault;
    o.cache_dir = cache_dir_;
    o.cache_env = options_.cache_env;
    o.write_cache = loaded_->lock->held();
    o.stop = stop_;
    close_index(); // a reader's index writes nothing on the way out
    o.min_epoch = min_epoch_;
    loaded_->index = std::make_unique<indexer::WorkspaceIndex>(root_, std::move(o));
    loaded_->index->reconcile();
    loaded_->index->load_answers();
    if (loaded_->index->load_report().source == indexer::LoadReport::Source::base) {
        // Before the first snapshot is published: a request cut short answers from that
        // one, and this checkout never had the files only the other one has.
        loaded_->index->drop_gone();
    }
    if (loaded_->role() == CacheRole::writer) {
        // Now, and not when a save waits for it. A reader opens each checkpoint of the
        // writer anew: it goes live only if it has something to integrate itself.
        loaded_->index->prepare_live();
    }
    for (const std::string& path : interactive_) {
        loaded_->index->set_interactive(path, true);
    }
    loaded_->live_epoch = ~std::uint64_t{0};
    loaded_->save_problem.clear();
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
    doing("loading the workspace");
    try {
        cache::ensure_private_dir(cache_dir_);
        auto loaded = std::make_unique<Loaded>();
        const std::size_t threads =
            options_.threads != 0 ? options_.threads : core::default_thread_count();
        loaded->bulk_pool =
            std::make_unique<core::BackgroundPool>(threads, core::Priority::background);
        loaded->pool = std::make_unique<core::BackgroundPool>(threads);
        loaded->lock = std::make_unique<CacheWriterLock>(cache_dir_);
        loaded->lock->try_acquire();
        loaded->watch = std::make_unique<CheckpointWatch>(cache_dir_);
        loaded->behind_since = options_.clock->now();
        loaded_ = std::move(loaded);
        open_index();
        log(core::LogLevel::info, "loaded as the cache " + std::string(to_string(loaded_->role())));
        publish_status();
        load_failed_.store(false);
    } catch (const std::exception& e) {
        loaded_.reset(); // never half-loaded: `loaded_` promises an index
        publish_status(e.what());
        load_failed_.store(true);
        throw;
    }
}

void WorkspaceHost::follow_lockfile() {
    try {
        // Whoever asked last — this tick, or a document's detection — may have
        // made the new registry current: what counts is the one the index has.
        if (languages_.current() == loaded_->languages) {
            return;
        }
        log(core::LogLevel::info, "ulsp.lock changed: reopening the index with its languages");
        open_index();
    } catch (const std::exception& e) {
        unload(); // no index to answer from: the next request loads, and fails, anew
        publish_status(e.what());
        throw;
    }
    publish_status();
}

void WorkspaceHost::rest_pools() {
    if (!loaded_) {
        return;
    }
    const bool ended = loaded_->pool->rest();
    if (loaded_->bulk_pool->rest() || ended) {
        core::release_thread_heap();
    }
}

void WorkspaceHost::return_memory() {
    const std::uint64_t replaced = loaded_->index->replaced();
    if (const auto& last = loaded_->returned; last && replaced - *last < return_memory_after) {
        return;
    }
    loaded_->returned = replaced;
    loaded_->pool->release_free_heaps();
    loaded_->bulk_pool->release_free_heaps();
    core::release_thread_heap();
}

void WorkspaceHost::unload() {
    if (!loaded_) {
        return;
    }
    close_index();
    loaded_.reset();
    languages_.drop_queries();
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

indexer::SnapshotPtr WorkspaceHost::demand(const Demand& demand, const std::stop_token& stop,
                                           const Looked& looked) {
    const bool walks = !loaded_; // a load looks everywhere
    ensure_loaded();
    background_failed_ = false; // a request retries what the background gave up on
    follow_lockfile();
    auto& index = *loaded_->index;
    if (demand.everywhere && !walks) {
        index.look_everywhere();
    }
    catch_up(looked);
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
    index.drop_gone();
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
    const PathSet seed = select_seed(pending, root_, demand, options_.demand, *loaded_->languages,
                                     *loaded_->pool, stop);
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
    if (!loaded_) {
        return false;
    }
    try {
        keep_cache();
        if (background_failed_) {
            return false;
        }
        follow_lockfile();
        return_memory();
        auto& index = *loaded_->index;
        doing("reading what changed on disk");
        index.pump_events(0ms);
        // Lost events or a new skip change no file: still news. That the index could not be saved
        // stays said until a request comes, or one is. Compared with what was published, which
        // this thread alone writes: `status()` looks at the directory as well, and one that is
        // gone would be news at every tick.
        if (watch_health() != status_.watch ||
            config_problem() != (status_.problem == loaded_->save_problem ? "" : status_.problem) ||
            !index.pending().empty() || status_.files_pending != 0) {
            publish_status(); // with files pending also what the next step works on
        } else {
            doing({});
        }
        if (loaded_->role() == CacheRole::reader) {
            const bool takeover = loaded_->lock->try_acquire();
            const bool published = takeover || loaded_->watch->changed();
            // Another version's checkpoint (an older daemon after an upgrade): reopening
            // it would only discard it again, and the index built here from source with it.
            if (published && index.built_from_source() && !index.cache_readable()) {
                if (takeover) {
                    index.start_writing();
                    log(core::LogLevel::info,
                        "the cache writer left: taking over writing from this process's index");
                    publish_status();
                } else {
                    log(core::LogLevel::info, "the cache writer checkpointed in a format this "
                                              "binary cannot read: kept this process's index");
                }
            } else if (published) {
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
            if (loaded_->role() == CacheRole::reader && !index.built_from_source()) {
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
        if (index.look_again()) {
            return true;
        }
        tend_cache(); // when no request waits, and none waits for it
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

} // namespace ulsp::session
