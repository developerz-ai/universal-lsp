#include "engine/index/workspace_index.hpp"

#include "engine/core/heap.hpp"
#include "engine/watch/null_watcher.hpp"

#include <algorithm>
#include <future>
#include <set>
#include <stop_token>
#include <string_view>
#include <system_error>
#include <utility>

namespace ulsp::indexer {
namespace {

namespace fs = std::filesystem;

fs::path canonical_root(const fs::path& root) {
    std::error_code ec;
    fs::path real = fs::canonical(root, ec);
    if (ec || !fs::is_directory(real, ec)) {
        throw core::IoError("indexer::WorkspaceIndex",
                            "workspace root '" + root.string() + "' is not a directory",
                            "pass an existing directory");
    }
    return real;
}

IndexOptions checked(IndexOptions options) {
    if (options.registry == nullptr || options.pool == nullptr || options.clock == nullptr) {
        throw core::InvariantError("indexer::WorkspaceIndex",
                                   "registry, pool and clock are required",
                                   "fill IndexOptions before opening an index");
    }
    return options;
}

} // namespace

WorkspaceIndex::WorkspaceIndex(const fs::path& root, IndexOptions options)
    : root_(canonical_root(root)), options_(checked(std::move(options))),
      live_(root_.string(), options_.registry), published_(live_.publish({}, nullptr)),
      committer_(*options_.pool) {
    if (options_.cache_dir) {
        cache::ensure_private_dir(*options_.cache_dir);
        usage_.emplace(*options_.cache_dir, root_, options_.clock->wall_now());
    }
    load();
    epoch_ = std::max(epoch_, options_.min_epoch);
}

WorkspaceIndex::~WorkspaceIndex() {
    if (prefetch_.valid()) {
        prefetch_.wait(); // it reads body_, which dies with this
    }
    try {
        checkpoint();
    } catch (const std::exception& e) {
        log(core::LogLevel::error, std::string("shutdown checkpoint failed: ") + e.what());
    }
    try {
        if (usage_) {
            usage_->note_use(options_.clock->wall_now()); // a long session is a use too
        }
    } catch (const std::exception& e) {
        log(core::LogLevel::warn, std::string("cannot stamp the cache's last use: ") + e.what());
    }
}

void WorkspaceIndex::log(core::LogLevel level, const std::string& message,
                         std::source_location at) const {
    if (options_.log != nullptr && options_.log->enabled(level)) {
        options_.log->log(level, "[" + root_.string() + "] " + message, {}, at);
    }
}

FactsLookup WorkspaceIndex::lookup() const {
    FactsLookup below = base_ ? base_->lookup() : FactsLookup{};
    return [this, below = std::move(below)](const analysis::extract::FactsKey& key) {
        if (auto hit = live_.find(key)) {
            return hit;
        }
        if (const auto it = reuse_.find(key); it != reuse_.end()) {
            return it->second;
        }
        return below ? below(key) : std::shared_ptr<const Extracted>{};
    };
}

void WorkspaceIndex::load() {
    const auto start = options_.clock->now();
    std::optional<fs::path> base_dir = options_.base_dir;
    if (!base_dir && options_.auto_base && options_.cache_dir) {
        base_dir = cache::default_base_dir(root_, options_.cache_env);
        std::error_code same;
        if (base_dir && fs::equivalent(*base_dir, *options_.cache_dir, same)) {
            base_dir.reset();
        }
    }
    if (base_dir) {
        try {
            base_ = cache::OverlayBase::open(*base_dir, health_);
        } catch (const cache::CacheRejected& e) {
            log(core::LogLevel::warn, "overlay base unusable, indexing without it: " + e.problem());
        }
    }
    std::error_code ec;
    if (options_.cache_dir && options_.load_cache &&
        fs::exists(*options_.cache_dir / cache::index_file, ec)) {
        try {
            if (usage_ && !usage_->replaced().empty()) {
                throw cache::CacheRejected("indexer::WorkspaceIndex", usage_->replaced());
            }
            auto reader = std::make_unique<cache::CheckpointReader>(*options_.cache_dir);
            if (reader->meta().root != root_.string()) {
                throw cache::CacheRejected("indexer::WorkspaceIndex",
                                           "checkpoint is of '" + reader->meta().root +
                                               "', not of '" + root_.string() + "'");
            }
            // A checkpoint taken over a base (`sync --base`) keeps only its
            // delta: follow the base it names when none was given.
            if (!base_ && !reader->meta().base_dir.empty()) {
                try {
                    base_ = cache::OverlayBase::open(reader->meta().base_dir, health_);
                } catch (const cache::CacheRejected& e) {
                    log(core::LogLevel::warn,
                        "the checkpoint's overlay base is unusable: " + e.problem());
                }
            }
            open_head(std::move(reader), LoadReport::Source::own);
        } catch (const cache::CacheRejected& e) {
            load_.discarded = e.problem();
        }
        if (!load_.discarded.empty()) {
            log(core::LogLevel::warn,
                "discarding the cached index, rebuilding from source: " + load_.discarded);
        }
    }
    if (load_.source == LoadReport::Source::none && base_ && options_.load_cache) {
        try {
            open_head(std::make_unique<cache::CheckpointReader>(base_->dir()),
                      LoadReport::Source::base);
        } catch (const cache::CacheRejected& e) {
            log(core::LogLevel::warn, "cannot start from the overlay base: " + e.problem());
        }
    }
    if (base_) {
        try {
            cache::touch_usage(base_->dir(), options_.clock->wall_now()); // keeps it from the sweep
        } catch (const core::IoError& e) {
            log(core::LogLevel::warn, "cannot stamp the overlay base's last use: " + e.problem());
        }
    }
    load_.elapsed = options_.clock->now() - start;
}

void WorkspaceIndex::open_head(std::unique_ptr<cache::CheckpointReader> reader,
                               LoadReport::Source source) {
    const cache::CheckpointMeta& meta = reader->meta();
    workspace::FileTable seed;
    try {
        seed = workspace::FileTable::restore(reader->files());
    } catch (const core::InvariantError& e) {
        throw cache::CacheRejected("indexer::WorkspaceIndex", "file table: " + e.problem());
    }
    // The body is needed before anything can be answered or applied; a
    // no-op sync can skip it only when no record can be stale.
    bool stale_languages = false;
    std::set<std::string_view> known;
    for (const auto& [id, version] : reader->languages()) {
        const auto* language = options_.registry->find(id);
        stale_languages =
            stale_languages || language == nullptr || language->extractor_version() != version;
        known.insert(id);
    }
    languages_moved_ = stale_languages || known.size() != options_.registry->languages().size() ||
                       std::ranges::any_of(options_.registry->languages(),
                                           [&](const auto& l) { return !known.contains(l->id()); });
    const std::string base_dir = base_ ? base_->dir().string() : std::string();
    needs_body_ = source == LoadReport::Source::base || !meta.complete || languages_moved_ ||
                  meta.base_dir != base_dir;
    seed_ = std::move(seed);
    epoch_ = meta.epoch;
    sequence_ = source == LoadReport::Source::own ? meta.sequence : 0;
    dirty_ = source == LoadReport::Source::base;
    load_.source = source;
    // Warm from our own complete checkpoint: as fresh as one just written.
    cache_complete_ = source == LoadReport::Source::own && !needs_body_;
    if (source == LoadReport::Source::own) {
        last_checkpoint_ = options_.clock->now();
        own_checkpoint_ = reader->fingerprint();
    }
    body_ = std::move(reader);
}

void WorkspaceIndex::prefetch_answers() {
    if (!body_ || prefetch_.valid()) {
        return;
    }
    auto done = std::make_shared<std::promise<cache::LoadedCheckpoint>>();
    prefetch_ = done->get_future();
    // The reader stays in body_ until load_answers, which waits for this.
    options_.pool->submit(0, [done, reader = body_.get(),
                              lookup = base_ ? base_->lookup() : FactsLookup{},
                              health = health_](const std::stop_token& /*stop*/) {
        try {
            done->set_value(reader->load(lookup, health));
        } catch (...) {
            done->set_exception(std::current_exception());
        }
    });
}

void WorkspaceIndex::load_answers() {
    if (!body_) {
        return;
    }
    const auto reader = std::move(body_);
    const auto start = options_.clock->now();
    try {
        auto loaded = prefetch_.valid()
                          ? prefetch_.get()
                          : reader->load(base_ ? base_->lookup() : FactsLookup{}, health_);
        load_.decode = options_.clock->now() - start;
        adopt(std::move(loaded));
        load_.publish = options_.clock->now() - start - load_.decode;
    } catch (const core::Error& e) {
        // Checksums passed, yet the content disagrees with itself.
        discard_cache("checkpoint inconsistent: " + e.problem(), true);
    }
    needs_body_ = false;
}

std::future<void> WorkspaceIndex::prepare_live() {
    load_answers();
    auto done = std::make_shared<std::promise<void>>();
    auto ready = done->get_future();
    committer_.post([this, done] {
        try {
            for (const std::string& problem : live_.prepare().problems) {
                log(core::LogLevel::warn, problem);
            }
        } catch (const std::exception& e) {
            // The next apply retries going live and reports the failure there.
            log(core::LogLevel::warn, std::string("preparing the committer failed: ") + e.what());
        }
        core::release_free_heap(); // the decoded resolutions were a transient
        done->set_value();
    });
    return ready;
}

void WorkspaceIndex::reconcile() {
    if (ws_) {
        return;
    }
    auto watcher =
        options_.watcher ? options_.watcher(root_) : std::make_unique<watch::NullWatcher>();
    try {
        ws_ = std::make_unique<workspace::Workspace>(root_, *options_.pool, *options_.clock,
                                                     std::move(watcher), options_.git_env,
                                                     std::move(seed_), options_.stop);
    } catch (...) {
        dirty_ = false; // the file table went with it: nothing left worth a checkpoint
        throw;
    }
    publish(false);
}

void WorkspaceIndex::absorb() {
    if (!ws_) {
        return;
    }
    workspace::SettleResult since = ws_->settle(absorbed_);
    absorbed_ = since.epoch;
    for (std::string& path : since.changed) {
        pending_.insert(std::move(path));
    }
    if (!since.complete) { // older than the change log: compare everything
        for (const auto& stored : ws_->files().stored()) {
            pending_.insert(stored.path);
        }
        for (const auto& record : live_.records()) {
            pending_.insert(record->path);
        }
    }
}

void WorkspaceIndex::publish(bool rebuilt) {
    absorb();
    IndexStatus status{epoch_, pending_.size(), ws_ != nullptr,
                       ws_ ? ws_->files().live_count() : 0};
    if (!rebuilt) {
        published_.publish(IndexSnapshot::restatus(*published_.acquire(), status));
        return;
    }
    on_committer([&] { published_.publish(live_.publish(status, published_.acquire().get())); });
}

bool WorkspaceIndex::complete() const noexcept {
    return ws_ != nullptr && pending_.empty() && ws_->epoch() == absorbed_;
}

SettleReport WorkspaceIndex::settle() {
    reconcile();
    return integrate();
}

void WorkspaceIndex::pump(std::chrono::milliseconds max_wait) {
    reconcile();
    ws_->pump(max_wait);
    if (!complete()) {
        integrate();
    }
}

SettleReport WorkspaceIndex::integrate_first(const std::set<std::string, std::less<>>& wanted) {
    reconcile();
    return integrate(&wanted);
}

void WorkspaceIndex::catch_up() {
    reconcile();
    discard_rejected();
    const workspace::Epoch before = ws_->epoch();
    static_cast<void>(ws_->settle(before));
    if (ws_->epoch() != before) {
        publish(false);
    }
}

void WorkspaceIndex::pump_events(std::chrono::milliseconds max_wait) {
    reconcile();
    discard_rejected();
    const workspace::Epoch before = ws_->epoch();
    ws_->pump(max_wait);
    if (ws_->epoch() != before) {
        publish(false);
    }
}

void WorkspaceIndex::set_interactive(const std::string& path, bool interactive) {
    reconcile();
    ws_->set_interactive(path, interactive);
}

} // namespace ulsp::indexer
