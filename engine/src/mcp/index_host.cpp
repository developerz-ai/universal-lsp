#include "engine/mcp/index_host.hpp"

#include "analysis/parse/language_registry.hpp"
#include "engine/cache/overlay.hpp"
#include "engine/watch/watcher.hpp"

#include <future>
#include <system_error>

namespace ulsp::mcp {
namespace {

namespace fs = std::filesystem;

std::string init_fix(const fs::path& root) {
    return "run `ulsp init " + root.string() + "` (the server picks the index up on the next call)";
}

} // namespace

IndexHost::IndexHost(IndexHostOptions options)
    : options_(std::move(options)),
      workers_(options_.threads == 0 ? core::default_thread_count() : options_.threads) {
    if (options_.clock == nullptr) {
        throw core::InvariantError("mcp::IndexHost", "no clock", "pass IndexHostOptions::clock");
    }
    std::error_code ec;
    if (!fs::is_directory(options_.root, ec)) {
        throw core::ConfigError("mcp::IndexHost",
                                "workspace '" + options_.root.string() + "' is not a directory",
                                "start `ulsp serve --mcp` in the project directory");
    }
    options_.root = fs::canonical(options_.root);
    cache_dir_ = cache::cache_dir_for(options_.root, options_.cache_env);
    cache::ensure_private_dir(cache_dir_);
    core::LogConfig config;
    config.file = cache_dir_ / cache::log_file;
    log_ = std::make_unique<core::Logger>(config, *options_.clock);
    owner_task_ = owner_.submit(0, [this](const std::stop_token& stop) { own(stop); });
}

IndexHost::~IndexHost() {
    owner_task_.cancel();
}

std::unique_ptr<indexer::WorkspaceIndex> IndexHost::open() {
    std::error_code ec;
    const bool own_cache = fs::exists(cache_dir_ / cache::index_file, ec);
    if (!own_cache && !options_.build_missing &&
        !cache::default_base_dir(options_.root, options_.cache_env)) {
        throw IndexUnavailable("no index for " + options_.root.string(), init_fix(options_.root));
    }
    indexer::IndexOptions o;
    o.registry = &analysis::parse::LanguageRegistry::builtin();
    o.pool = &workers_;
    o.clock = options_.clock;
    o.log = log_.get();
    o.cache_dir = cache_dir_;
    o.cache_env = options_.cache_env;
    o.watcher = options_.watcher ? options_.watcher : [](const fs::path& root) {
        return watch::make_native_watcher(root);
    };
    auto index = std::make_unique<indexer::WorkspaceIndex>(options_.root, std::move(o));
    const auto& load = index->load_report();
    if (load.source == indexer::LoadReport::Source::none && options_.build_missing) {
        index->settle(); // reconciles, then integrates the whole walk
        return index;
    }
    if (load.source == indexer::LoadReport::Source::none) {
        throw IndexUnavailable("the index for " + options_.root.string() + " is unusable" +
                                   (load.discarded.empty() ? "" : ": " + load.discarded),
                               init_fix(options_.root));
    }
    index->reconcile();
    index->load_answers();
    return index;
}

void IndexHost::publish(indexer::SnapshotPtr snap) {
    const std::scoped_lock lock(mutex_);
    latest_ = std::move(snap);
    state_ = State::ready;
    changed_.notify_all();
}

void IndexHost::fail(const std::stop_token& stop, std::string problem, std::string fix) {
    std::unique_lock lock(mutex_);
    state_ = State::missing;
    problem_ = std::move(problem);
    fix_ = std::move(fix);
    retry_ = false;
    changed_.notify_all();
    changed_.wait(lock, stop, [&] { return retry_; });
    state_ = State::opening;
}

void IndexHost::own(const std::stop_token& stop) {
    std::unique_ptr<indexer::WorkspaceIndex> index;
    while (!stop.stop_requested()) {
        try {
            if (!index) {
                index = open();
                publish(index->snapshot());
                continue;
            }
            std::deque<Job> jobs;
            {
                std::unique_lock lock(mutex_);
                changed_.wait_for(lock, stop, options_.pump_interval,
                                  [&] { return !jobs_.empty(); });
                jobs.swap(jobs_);
            }
            for (auto& job : jobs) {
                job(*index);
            }
            index->pump(std::chrono::milliseconds{0});
            index->maybe_checkpoint();
            const auto snap = index->snapshot();
            const std::scoped_lock lock(mutex_);
            latest_ = snap;
        } catch (const core::Error& e) {
            index.reset();
            fail(stop, e.problem(), e.fix());
        } catch (const std::exception& e) {
            index.reset();
            fail(stop, std::string("the index failed: ") + e.what(), init_fix(options_.root));
        }
    }
}

indexer::SnapshotPtr IndexHost::snapshot(std::chrono::milliseconds wait) {
    std::unique_lock lock(mutex_);
    if (state_ == State::missing) {
        retry_ = true; // the user may have run `ulsp init` since
        changed_.notify_all();
        changed_.wait(lock, [&] { return state_ != State::missing || !retry_; });
    }
    changed_.wait_for(lock, wait, [&] { return state_ != State::opening; });
    switch (state_) {
    case State::ready:
        return latest_;
    case State::missing:
        throw IndexUnavailable(problem_, fix_);
    case State::opening:
        break;
    }
    throw IndexUnavailable("the index for " + options_.root.string() + " is still loading",
                           "retry the call shortly", std::chrono::seconds{2});
}

SettleOutcome IndexHost::settle(std::chrono::milliseconds timeout) {
    SettleOutcome out;
    out.before = snapshot(timeout);
    auto done = std::make_shared<std::promise<indexer::SettleReport>>();
    auto result = done->get_future();
    {
        const std::scoped_lock lock(mutex_);
        jobs_.emplace_back([this, done](indexer::WorkspaceIndex& index) {
            try {
                auto report = index.settle();
                {
                    // Published before the caller wakes: its next call sees it.
                    const std::scoped_lock inner(mutex_);
                    latest_ = report.snapshot;
                }
                done->set_value(std::move(report));
            } catch (...) {
                done->set_exception(std::current_exception());
            }
        });
        changed_.notify_all();
    }
    if (result.wait_for(timeout) != std::future_status::ready) {
        out.after = out.before;
        return out;
    }
    const auto report = result.get();
    out.finished = true;
    out.after = report.snapshot;
    out.changed = report.changed;
    return out;
}

void IndexHost::audit(const std::string& line) {
    log_->log(core::LogLevel::info, "audit " + line);
}

void IndexHost::set_interactive(const std::string& path, bool interactive) {
    const std::scoped_lock lock(mutex_);
    jobs_.emplace_back([path, interactive](indexer::WorkspaceIndex& index) {
        index.set_interactive(path, interactive);
    });
    changed_.notify_all();
}

std::string IndexHost::problem() const {
    const std::scoped_lock lock(mutex_);
    return state_ == State::missing ? problem_ : std::string();
}

} // namespace ulsp::mcp
