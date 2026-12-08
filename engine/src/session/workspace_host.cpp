#include "engine/session/workspace_host.hpp"

#include "engine/core/thread_pool.hpp"
#include "engine/session/cache_writer.hpp"
#include "engine/session/memory_budget.hpp"
#include "engine/watch/watcher.hpp"

#include <algorithm>
#include <exception>
#include <utility>

namespace ulsp::session {
namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;

/// How often a waiting request looks at its stop token.
constexpr auto stop_poll = 20ms;

std::int64_t ticks(std::chrono::steady_clock::time_point t) noexcept {
    return t.time_since_epoch().count();
}

std::chrono::steady_clock::time_point from_ticks(std::int64_t n) noexcept {
    return std::chrono::steady_clock::time_point{std::chrono::steady_clock::duration{n}};
}

HostOptions checked(HostOptions options) {
    if (options.registry == nullptr || options.clock == nullptr || options.first_chunk == 0 ||
        options.max_chunk < options.first_chunk) {
        throw core::InvariantError("session::WorkspaceHost",
                                   "registry and clock are required; chunks must be 0 < first <= "
                                   "max",
                                   "fill HostOptions before hosting a workspace");
    }
    return options;
}

} // namespace

std::string_view to_string(HostState state) noexcept {
    switch (state) {
    case HostState::cold:
        return "cold";
    case HostState::indexing:
        return "indexing";
    case HostState::warm:
        return "warm";
    case HostState::evicted:
        return "evicted";
    }
    return "cold";
}

std::string_view to_string(CacheRole role) noexcept {
    switch (role) {
    case CacheRole::none:
        return "none";
    case CacheRole::writer:
        return "writer";
    case CacheRole::reader:
        return "reader";
    }
    return "none";
}

/// Everything a loaded workspace holds; destroyed index first (it
/// checkpoints through the pool), then the watch, the lock, the pool.
struct WorkspaceHost::Loaded {
    std::unique_ptr<core::BackgroundPool> pool;
    std::unique_ptr<CacheWriterLock> lock;
    std::unique_ptr<CheckpointWatch> watch;
    std::unique_ptr<indexer::WorkspaceIndex> index;
    std::vector<std::string> live;
    std::uint64_t live_epoch = ~std::uint64_t{0};
    std::uint64_t reloads = 0;

    CacheRole role() const noexcept { return lock->held() ? CacheRole::writer : CacheRole::reader; }

    Loaded() = default;
    ~Loaded() = default;
    Loaded(const Loaded&) = delete;
    Loaded& operator=(const Loaded&) = delete;
    Loaded(Loaded&&) = delete;
    Loaded& operator=(Loaded&&) = delete;
};

WorkspaceHost::WorkspaceHost(fs::path root, HostOptions options)
    : root_(std::move(root)), options_(checked(std::move(options))),
      cache_dir_(cache::cache_dir_for(root_, options_.cache_env)) {
    status_.root = root_.string();
    status_.cache_dir = cache_dir_.string();
    touch();
}

WorkspaceHost::~WorkspaceHost() {
    thread_.request_stop();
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

void WorkspaceHost::log(core::LogLevel level, const std::string& message) const {
    if (options_.log != nullptr && options_.log->enabled(level)) {
        options_.log->log(level, "[" + root_.string() + "] " + message);
    }
}

void WorkspaceHost::touch() noexcept {
    last_used_ns_.store(ticks(options_.clock->now()));
}

std::chrono::steady_clock::time_point WorkspaceHost::last_used() const noexcept {
    return from_ticks(last_used_ns_.load());
}

std::chrono::steady_clock::time_point WorkspaceHost::detached_at() const noexcept {
    return from_ticks(detached_ns_.load());
}

void WorkspaceHost::attach() noexcept {
    sessions_.fetch_add(1);
    touch();
}

void WorkspaceHost::detach() noexcept {
    detached_ns_.store(ticks(options_.clock->now()));
    sessions_.fetch_sub(1);
}

template <class F>
auto WorkspaceHost::post(F fn)
    -> std::future<decltype(fn(std::declval<const std::stop_token&>()))> {
    using T = decltype(fn(std::declval<const std::stop_token&>()));
    auto promise = std::make_shared<std::promise<T>>();
    std::future<T> future = promise->get_future();
    {
        const std::scoped_lock lock(queue_mutex_);
        queue_.emplace_back([promise, fn = std::move(fn)](const std::stop_token& stop) mutable {
            try {
                if constexpr (std::is_void_v<T>) {
                    fn(stop);
                    promise->set_value();
                } else {
                    promise->set_value(fn(stop));
                }
            } catch (...) {
                promise->set_exception(std::current_exception());
            }
        });
        if (!running_) {
            if (thread_.joinable()) {
                thread_.join(); // the previous one exited by itself
            }
            running_ = true;
            thread_ = std::jthread([this](const std::stop_token& stop) { run(stop); });
        }
    }
    queue_cv_.notify_all();
    return future;
}

Answerable WorkspaceHost::wait(std::future<indexer::SnapshotPtr> done, const std::stop_token& stop,
                               std::chrono::milliseconds deadline) const {
    const auto until = std::chrono::steady_clock::now() + deadline;
    while (done.wait_for(stop_poll) != std::future_status::ready) {
        if (stop.stop_requested()) {
            throw core::Cancelled("session::WorkspaceHost", "the request was cancelled",
                                  "expected after a client cancel");
        }
        if (std::chrono::steady_clock::now() >= until) {
            const std::scoped_lock lock(status_mutex_);
            return Answerable{latest_, true};
        }
    }
    return Answerable{done.get(), false};
}

Answerable WorkspaceHost::prepare(const Demand& demand, const std::stop_token& stop,
                                  std::chrono::milliseconds deadline) {
    touch();
    return wait(post([this, demand](const std::stop_token& host_stop) {
                    return this->demand(demand, host_stop);
                }),
                stop, deadline);
}

Answerable WorkspaceHost::settle(const std::stop_token& stop, std::chrono::milliseconds deadline) {
    touch();
    return wait(post([this](const std::stop_token& /*host_stop*/) {
                    ensure_loaded();
                    background_failed_ = false;
                    auto& index = *loaded_->index;
                    index.settle();
                    if (loaded_->role() == CacheRole::writer && index.dirty()) {
                        index.checkpoint(); // readers and the next reload start from here
                    }
                    publish_status();
                    return index.snapshot();
                }),
                stop, deadline);
}

void WorkspaceHost::load() {
    touch();
    // Fire and forget: ensure_loaded publishes a failure to status() itself.
    static_cast<void>(post([this](const std::stop_token& /*host_stop*/) { ensure_loaded(); }));
}

void WorkspaceHost::set_interactive(const std::string& path, bool interactive) {
    static_cast<void>(post([this, path, interactive](const std::stop_token& /*host_stop*/) {
        if (loaded_) {
            loaded_->index->set_interactive(path, interactive);
        }
    }));
}

std::future<void> WorkspaceHost::evict() {
    return post([this](const std::stop_token& /*host_stop*/) { unload(); });
}

HostStatus WorkspaceHost::status() const {
    const std::scoped_lock lock(status_mutex_);
    HostStatus out = status_;
    out.state = state_.load();
    out.sessions = sessions_.load();
    out.memory_bytes = memory_.load();
    out.last_used = last_used();
    return out;
}

indexer::SnapshotPtr WorkspaceHost::latest() const {
    const std::scoped_lock lock(status_mutex_);
    return latest_;
}

void WorkspaceHost::audit(const std::string& line) {
    const std::scoped_lock lock(audit_mutex_);
    if (!audit_log_) {
        cache::ensure_private_dir(cache_dir_);
        core::LogConfig config;
        config.file = cache_dir_ / cache::log_file;
        audit_log_ = std::make_unique<core::Logger>(config, *options_.clock);
    }
    audit_log_->log(core::LogLevel::info, "audit " + line);
}

void WorkspaceHost::run(const std::stop_token& stop) {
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
    o.registry = options_.registry;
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
    loaded_->index.reset(); // a reader's index writes nothing on the way out
    loaded_->index = std::make_unique<indexer::WorkspaceIndex>(root_, std::move(o));
    loaded_->index->reconcile();
    loaded_->index->load_answers();
    loaded_->live_epoch = ~std::uint64_t{0};
    chunk_ = options_.first_chunk;
    background_failed_ = false;
}

void WorkspaceHost::ensure_loaded() {
    if (loaded_) {
        return;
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
    } catch (const core::Error& e) {
        loaded_.reset();
        publish_status(e.what());
        throw;
    }
}

void WorkspaceHost::unload() {
    if (!loaded_) {
        return;
    }
    loaded_.reset(); // the index checkpoints first when this process writes
    memory_.store(0);
    state_.store(HostState::evicted);
    {
        const std::scoped_lock lock(status_mutex_);
        latest_.reset();
        status_.role = CacheRole::none;
    }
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
    const auto pending = index.snapshot()->status().pending;
    if (pending.empty()) {
        return index.snapshot();
    }
    if (pending.size() <= options_.integrate_all_below) {
        index.settle(); // a handful: cheaper than choosing
        publish_status();
        return index.snapshot();
    }
    if (demand.empty()) {
        return index.snapshot();
    }
    const PathSet waiting(pending.begin(), pending.end());
    const auto integrate = [&](const PathSet& files) {
        PathSet wanted;
        std::ranges::copy_if(files, std::inserter(wanted, wanted.end()),
                             [&](const std::string& p) { return waiting.contains(p); });
        if (!wanted.empty()) {
            index.integrate_first(wanted);
        }
    };
    // Seeds come from the pending files only: an integrated file already answers
    // through the index, and the content scan shrinks as indexing proceeds.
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
    focus_ = std::move(all);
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
        if (loaded_->role() == CacheRole::reader) {
            const bool takeover = loaded_->lock->try_acquire();
            if (takeover || loaded_->watch->changed()) {
                log(core::LogLevel::info, takeover ? "the cache writer left: taking over writing"
                                                   : "reloading the writer's new checkpoint");
                open_index();
                ++loaded_->reloads;
                publish_status();
                return true;
            }
            return false; // the bulk is the writer's job
        }
        const auto pending = index.snapshot()->status().pending;
        if (!pending.empty()) {
            const auto ordered = prioritize(pending, focus_);
            const PathSet chunk(ordered.begin(),
                                ordered.begin() +
                                    static_cast<std::ptrdiff_t>(std::min(chunk_, ordered.size())));
            index.integrate_first(chunk);
            chunk_ = std::min(chunk_ * 2, options_.max_chunk);
            publish_status();
            return true;
        }
        if (index.dirty() && index.complete()) {
            index.checkpoint(); // complete: readers and reloads start from here
            publish_status();
        } else {
            index.maybe_checkpoint();
        }
    } catch (const std::exception& e) {
        // One workspace's failure must not end the thread every request to it waits on.
        background_failed_ = true; // until the next request retries
        log(core::LogLevel::error, std::string("background indexing stopped: ") + e.what());
        publish_status(e.what());
    }
    return false;
}

void WorkspaceHost::publish_status(std::string problem) {
    HostStatus next;
    indexer::SnapshotPtr snap;
    if (loaded_ && loaded_->index) {
        const auto& index = *loaded_->index;
        snap = index.snapshot();
        next.files_done = snap->files().size();
        next.files_pending = snap->status().pending.size();
        next.epoch = index.epoch();
        next.complete = index.complete();
        next.role = loaded_->role();
        next.reloads = loaded_->reloads;
        memory_.store(estimate_bytes(*snap));
        state_.store(next.complete ? HostState::warm : HostState::indexing);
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
