#include "engine/index/workspace_index.hpp"

#include "engine/core/heap.hpp"
#include "engine/index/history.hpp"
#include "engine/index/unread_files.hpp"
#include "engine/watch/null_watcher.hpp"

#include <algorithm>
#include <future>
#include <iterator>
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
    if (options.bulk_pool == nullptr) {
        options.bulk_pool = options.pool;
    }
    return options;
}

} // namespace

WorkspaceIndex::WorkspaceIndex(const fs::path& root, IndexOptions options)
    : root_(canonical_root(root)), options_(checked(std::move(options))),
      included_(options_.registry),
      published_(LiveIndex(root_.string(), options_.registry).publish({}, nullptr)),
      committer_(*options_.pool, {.live = LiveIndex(root_.string(), options_.registry)}) {
    if (options_.cache_dir) {
        cache::ensure_private_dir(*options_.cache_dir);
        usage_.emplace(*options_.cache_dir, root_, options_.clock->wall_now());
        log_stamp();
        try {
            History::carry_over(*options_.cache_dir, root_);
        } catch (const std::exception& e) {
            log(core::LogLevel::warn, std::string("piped-in history left behind: ") + e.what());
        }
    }
    load();
    epoch_ = std::max(epoch_, options_.min_epoch);
}

WorkspaceIndex::~WorkspaceIndex() {
    if (prefetch_.valid()) {
        prefetch_.wait(); // it reads body_, which dies with this
    }
    stop_preparing_.request_stop();
    try {
        checkpoint();
    } catch (const std::exception& e) {
        log(core::LogLevel::error, std::string("shutdown checkpoint failed: ") + e.what());
    }
    if (usage_) {
        usage_->note_use(options_.clock->wall_now()); // a long session is a use too
        log_stamp();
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
        if (auto hit = held_.find(key)) {
            return hit;
        }
        if (const auto it = reuse_.find(key); it != reuse_.end()) {
            return it->second;
        }
        return below ? below(key) : std::shared_ptr<const Extracted>{};
    };
}

std::string WorkspaceIndex::open_base(const std::optional<fs::path>& dir) {
    if (!dir) {
        return {};
    }
    try {
        base_ = cache::OverlayBase::open(*dir, health_);
        return {};
    } catch (const cache::CacheRejected& e) {
        log(core::LogLevel::warn, "overlay base unusable, indexing without it: " + e.problem());
        return e.problem();
    }
}

std::optional<fs::path> WorkspaceIndex::another_checkout() const {
    if (!options_.auto_base || !options_.load_cache || !options_.cache_dir) {
        return std::nullopt;
    }
    auto dir = cache::default_base_dir(root_, options_.cache_env);
    std::error_code ec;
    return dir && fs::equivalent(*dir, *options_.cache_dir, ec) ? std::nullopt : dir;
}

void WorkspaceIndex::load() {
    const auto start = options_.clock->now();
    load_.base_refused = open_base(options_.base_dir);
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
            // A checkpoint taken over a base keeps only its delta: follow the base it
            // names when none was given. With that one gone (a worktree removed), the
            // facts it held are most likely in another checkout's index.
            if (!base_ && !reader->meta().base_dir.empty()) {
                static_cast<void>(open_base(reader->meta().base_dir));
                if (!base_) {
                    static_cast<void>(open_base(another_checkout()));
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
    if (load_.source == LoadReport::Source::none && !base_) {
        static_cast<void>(open_base(another_checkout()));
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

std::shared_future<void> WorkspaceIndex::prepare_live() {
    load_answers();
    auto done = std::make_shared<std::promise<void>>();
    prepared_ = done->get_future().share();
    committer_live_ = true;
    stop_preparing_ = {};
    committer_.post([this, done, stop = stop_preparing_.get_token()](Committer& committer) {
        try {
            const auto start = options_.clock->now();
            const ApplyStats stats = committer.live.prepare(stop);
            for (const auto& problem : stats.problems) {
                log(core::LogLevel::warn, problem.what);
            }
            if (!stats.resolved_anew.empty()) {
                log(core::LogLevel::error, stats.resolved_anew);
            }
            if (stats.restored || stats.materialized) {
                const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(
                    options_.clock->now() - start);
                log(core::LogLevel::info,
                    "the code graph is loaded, " + std::to_string(took.count()) + " ms");
            }
        } catch (const std::exception& e) {
            // The next apply retries going live and reports the failure there.
            log(core::LogLevel::warn, std::string("preparing the committer failed: ") + e.what());
        }
        core::release_free_heap(); // the decoded resolutions were a transient
        done->set_value();
    });
    return prepared_;
}

bool WorkspaceIndex::preparing() const {
    return prepared_.valid() &&
           prepared_.wait_for(std::chrono::seconds(0)) != std::future_status::ready;
}

void WorkspaceIndex::reconcile() {
    if (ws_) {
        return;
    }
    auto watcher =
        options_.watcher ? options_.watcher(root_) : std::make_unique<watch::NullWatcher>();
    std::vector<std::int64_t> verified; // by row: the table keeps them as it is taken over
    verified.reserve(seed_.rows());
    for (std::uint32_t row = 0; row < seed_.rows(); ++row) {
        verified.push_back(seed_.verified_ns(core::FileId(row)));
    }
    try {
        ws_ = std::make_unique<workspace::Workspace>(root_, *options_.pool, *options_.clock,
                                                     std::move(watcher), options_.git_env,
                                                     std::move(seed_), options_.stop);
    } catch (...) {
        dirty_ = false; // the file table went with it: nothing left worth a checkpoint
        throw;
    }
    publish(false);
    if (!pending_.empty() || needs_body_) {
        return; // what integrates files asks for a checkpoint, and not before it has them
    }
    // Read again, for their stat was another or proved nothing, and proven now. Many of them
    // are worth a checkpoint though no file changed: every process after this one would read
    // them too. Few are read in less time than it takes to write one.
    std::size_t learned = 0;
    for (std::uint32_t row = 0; row < verified.size(); ++row) {
        const core::FileId file(row);
        const auto& table = ws_->files();
        learned +=
            table.verified_ns(file) != verified[row] && table.unchanged(file, table.stat(file))
                ? 1U
                : 0U;
    }
    dirty_ = dirty_ || (learned > bulk_batch && learned > verified.size() / 4);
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
        for (const auto& record : held_.records()) {
            pending_.insert(record->path);
        }
    }
}

IndexStatus WorkspaceIndex::status() {
    if (ws_ && (!left_out_ || left_out_version_ != ws_->left_out_version())) {
        left_out_version_ = ws_->left_out_version();
        left_out_ =
            std::make_shared<const workspace::LeftOutReport>(ws_->left_out([this](auto path) {
                return holds_calls(*options_.registry, path, ws_->config().language(path));
            }));
    }
    IndexStatus now{epoch_, pending_.size(), ws_ != nullptr, ws_ ? ws_->files().live_count() : 0,
                    left_out_};
    now.config = ws_ ? ws_->shared_config() : nullptr;
    now.too_large = ws_ ? source_too_large(*ws_, *options_.registry) : nullptr;
    now.unreadable = ws_ ? source_unreadable(*ws_, *options_.registry) : nullptr;
    return now;
}

void WorkspaceIndex::publish(bool rebuilt) {
    absorb();
    const IndexStatus now = status();
    const SnapshotPtr last = published_.acquire();
    if (!rebuilt) {
        publish_signed(IndexSnapshot::restatus(*last, now));
        return;
    }
    publish_signed(committer_.run(
        [&](Committer& committer) { return committer.live.publish(now, last.get()); }));
}

void WorkspaceIndex::publish_signed(const SnapshotPtr& next) {
    IndexStatus status = next->status();
    proofs_ = ws_ ? ws_->proofs() : 0;
    status.signatures =
        status.reconciled && status.pending <= bulk_batch ? signatures(next->files()) : nullptr;
    published_.publish(IndexSnapshot::restatus(*next, std::move(status)));
}

std::shared_ptr<const std::vector<std::uint64_t>>
WorkspaceIndex::signatures(std::span<const RecordPtr> files) const {
    std::vector<std::uint64_t> out;
    out.reserve(files.size());
    const auto& table = ws_->files();
    for (const RecordPtr& record : files) {
        const auto id = table.find(record->path);
        // Of other bytes than were parsed, the stat says nothing of these, and a pending file may
        // be one of them.
        out.push_back(id && table.hash(*id) == record->content && !pending_.contains(record->path)
                          ? table.signature(*id)
                          : 0);
    }
    return std::make_shared<const std::vector<std::uint64_t>>(std::move(out));
}

bool WorkspaceIndex::complete() const noexcept {
    return ws_ != nullptr && pending_.empty() && ws_->epoch() == absorbed_;
}

SettleReport WorkspaceIndex::settle() {
    reconcile();
    SettleReport report = integrate();
    if (look_again()) {
        // It took longer than the files it began with needed to be provable: now, once, and
        // not by every process that starts from the cache this one leaves.
        while (look_again()) {
        }
        const SettleReport late = integrate(); // what was written meanwhile
        report.snapshot = late.snapshot;
        report.changed += late.changed;
        report.parsed += late.parsed;
        report.reused += late.reused;
        report.failed += late.failed;
    }
    // No file to index is an answer too: without a checkpoint of it the next process would
    // say there is no index, right after `init` said it made one.
    dirty_ = dirty_ || (!own_checkpoint_ && !checkpointing());
    return report;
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

SettleReport WorkspaceIndex::integrate_unsaved(const std::set<std::string, std::less<>>& wanted) {
    const bool due = dirty_;
    SettleReport report = integrate_first(wanted);
    dirty_ = due;
    return report;
}

std::size_t WorkspaceIndex::look_at_unwatched() {
    reconcile();
    return ws_->look_at_unwatched();
}

void WorkspaceIndex::look_everywhere() {
    reconcile();
    ws_->look_everywhere();
}

void WorkspaceIndex::catch_up() {
    reconcile();
    discard_rejected();
    const workspace::Epoch before = ws_->epoch();
    static_cast<void>(ws_->settle(before));
    publish_since(before);
}

void WorkspaceIndex::pump_events(std::chrono::milliseconds max_wait) {
    reconcile();
    discard_rejected();
    const workspace::Epoch before = ws_->epoch();
    ws_->pump(max_wait);
    publish_since(before);
}

bool WorkspaceIndex::look_again() {
    reconcile();
    const auto looked = ws_->look_again();
    if (ws_->proofs() != proofs_) {
        // Not `publish`, which commits what the debouncer still holds.
        publish_signed(published_.acquire());
    }
    return looked != 0;
}

void WorkspaceIndex::publish_since(workspace::Epoch before) {
    const bool looked = std::exchange(looks_, ws_->looks()) != ws_->looks();
    if (ws_->epoch() != before || ws_->left_out_version() != left_out_version_ ||
        snapshot()->status().config != ws_->shared_config() || ws_->proofs() != proofs_ ||
        (looked && !says_unreadable(snapshot()->status(), *ws_, *options_.registry))) {
        publish(false);
    }
}

void WorkspaceIndex::set_interactive(const std::string& path, bool interactive) {
    reconcile();
    ws_->set_interactive(path, interactive);
}

} // namespace ulsp::indexer
