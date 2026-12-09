#include "engine/index/workspace_index.hpp"

#include "engine/core/heap.hpp"
#include "engine/watch/null_watcher.hpp"

#include <future>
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
    : root_(canonical_root(root)), options_(checked(std::move(options))), live_(root_.string()),
      published_(live_.publish({}, nullptr)), committer_(*options_.pool) {
    if (options_.cache_dir) {
        cache::ensure_private_dir(*options_.cache_dir);
        usage_.emplace(*options_.cache_dir, root_, options_.clock->wall_now());
    }
    load();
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

void WorkspaceIndex::log(core::LogLevel level, const std::string& message) const {
    if (options_.log != nullptr && options_.log->enabled(level)) {
        options_.log->log(level, "[" + root_.string() + "] " + message);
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
            base_ = cache::OverlayBase::open(*base_dir);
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
                    base_ = cache::OverlayBase::open(reader->meta().base_dir);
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
    for (const auto& [id, version] : reader->languages()) {
        const auto* language = options_.registry->find(id);
        stale_languages =
            stale_languages || language == nullptr || language->extractor_version() != version;
    }
    const std::string base_dir = base_ ? base_->dir().string() : std::string();
    needs_body_ = source == LoadReport::Source::base || !meta.complete || stale_languages ||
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
    options_.pool->submit(
        0, [done, reader = body_.get(),
            lookup = base_ ? base_->lookup() : FactsLookup{}](const std::stop_token& /*stop*/) {
            try {
                done->set_value(reader->load(lookup));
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
        auto loaded = prefetch_.valid() ? prefetch_.get()
                                        : reader->load(base_ ? base_->lookup() : FactsLookup{});
        load_.decode = options_.clock->now() - start;
        adopt(std::move(loaded));
        load_.publish = options_.clock->now() - start - load_.decode;
    } catch (const core::Error& e) {
        // Checksums passed, yet the content disagrees with itself: discard it
        // all. Files the walk already matched against its table are re-read.
        load_.source = LoadReport::Source::none;
        load_.discarded = "checkpoint inconsistent: " + e.problem();
        cache_complete_ = false;
        last_checkpoint_.reset();
        log(core::LogLevel::warn,
            "discarding the cached index, rebuilding from source: " + load_.discarded);
        if (ws_) {
            for (const auto& stored : ws_->files().stored()) {
                forced_.insert(stored.path);
            }
        }
        seed_ = {};
    }
    needs_body_ = false;
}

void WorkspaceIndex::adopt(cache::LoadedCheckpoint loaded) {
    std::set<std::string, std::less<>> stale;
    std::set<std::string> languages;
    for (const auto& record : loaded.state.records) {
        if (record->is_config()) {
            continue;
        }
        const auto& id = record->extracted->summary().language;
        const auto* language = options_.registry->find(id);
        if (language == nullptr ||
            language->extractor_version() != record->extracted->key.extractor_version) {
            stale.insert(record->path);
            languages.insert(id);
        }
    }
    load_.bytes = loaded.bytes;
    if (loaded.state.model == nullptr) {
        // The base lost facts some records need: the view names records that
        // are gone. Start empty; every file re-integrates, reusing every fact
        // that is left (only the missing ones parse).
        for (auto& [key, extracted] : loaded.extracted) {
            reuse_.emplace(key, std::move(extracted));
        }
        for (const auto& record : loaded.state.records) {
            if (!record->is_config()) {
                reuse_.emplace(record->extracted->key, record->extracted);
            }
        }
        for (const auto& stored : ws_ ? ws_->files().stored() : seed_.stored()) {
            forced_.insert(stored.path);
        }
        load_.stale_files = loaded.missing_facts.size();
        dirty_ = true;
        cache_complete_ = false; // a reload would hit the same gap
        log(core::LogLevel::info, std::to_string(loaded.missing_facts.size()) +
                                      " files' facts are gone from the overlay base: "
                                      "re-integrating the workspace");
        return;
    }
    if (load_.source == LoadReport::Source::own) {
        segments_ = loaded.state.segments;
        packs_ = loaded.state.packs;
    }
    LiveIndex live(root_.string());
    live.adopt(loaded.state.model, std::move(loaded.resolutions), loaded.state.meta.node_end);
    forced_.insert(stale.begin(), stale.end());
    auto first = live.publish(
        {epoch_, pending_paths(), ws_ != nullptr, ws_ ? ws_->files().live_count() : 0}, nullptr);
    on_committer([&] { live_ = std::move(live); });
    published_.publish(std::move(first));
    load_.stale_files = stale.size();
    load_.invalidated_languages.assign(languages.begin(), languages.end());
    if (!languages.empty()) {
        std::string list;
        for (const auto& l : languages) {
            list += (list.empty() ? "" : ", ") + l;
        }
        log(core::LogLevel::info, "extractor version changed for " + list + ": re-extracting " +
                                      std::to_string(stale.size()) + " files");
    }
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
    ws_ = std::make_unique<workspace::Workspace>(root_, *options_.pool, *options_.clock,
                                                 std::move(watcher), options_.git_env,
                                                 std::move(seed_));
    publish(false);
}

std::vector<std::string> WorkspaceIndex::pending_paths() const {
    std::set<std::string> pending(forced_.begin(), forced_.end());
    if (ws_) {
        for (auto& path : ws_->settle(integrated_).changed) {
            pending.insert(std::move(path));
        }
    }
    return {pending.begin(), pending.end()};
}

void WorkspaceIndex::publish(bool rebuilt) {
    IndexStatus status{epoch_, pending_paths(), ws_ != nullptr,
                       ws_ ? ws_->files().live_count() : 0};
    if (!rebuilt) {
        published_.publish(IndexSnapshot::restatus(*published_.acquire(), std::move(status)));
        return;
    }
    on_committer([&] { published_.publish(live_.publish(status, published_.acquire().get())); });
}

bool WorkspaceIndex::complete() const noexcept {
    return ws_ != nullptr && forced_.empty() && ws_->epoch() == integrated_;
}

SettleReport WorkspaceIndex::settle() {
    reconcile();
    return integrate();
}

void WorkspaceIndex::pump(std::chrono::milliseconds max_wait) {
    reconcile();
    ws_->pump(max_wait);
    if (ws_->epoch() != integrated_ || !forced_.empty()) {
        integrate();
    }
}

SettleReport WorkspaceIndex::integrate_first(const std::set<std::string, std::less<>>& wanted) {
    reconcile();
    return integrate(&wanted);
}

void WorkspaceIndex::pump_events(std::chrono::milliseconds max_wait) {
    reconcile();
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

SettleReport WorkspaceIndex::integrate(const std::set<std::string, std::less<>>* only) {
    if (needs_body_) {
        load_answers(); // may queue stale files into forced_
    }
    const workspace::SettleResult since = ws_->settle(integrated_);
    if (!since.changed.empty() || !since.complete || !forced_.empty()) {
        load_answers(); // integrating needs the records and the resolutions
    }
    const workspace::FileTable& table = ws_->files();
    std::set<std::string, std::less<>> paths = std::move(forced_);
    forced_.clear();
    paths.insert(since.changed.begin(), since.changed.end());
    if (!since.complete) { // older than the change log: compare everything
        for (const auto& stored : table.stored()) {
            paths.insert(stored.path);
        }
        for (const auto& record : live_.records()) {
            paths.insert(record->path);
        }
    }
    if (only != nullptr) { // demand: the rest stays pending, integrated later
        for (auto it = paths.begin(); it != paths.end();) {
            if (only->contains(*it)) {
                ++it;
            } else {
                forced_.insert(paths.extract(it++));
            }
        }
    }
    std::vector<ExtractRequest> requests;
    std::vector<core::JobTicket> tickets;
    std::vector<std::string> removals;
    for (const std::string& path : paths) {
        const auto id = table.find(path);
        if (id && table.live(*id)) {
            core::JobTicket ticket = ws_->generations().begin(*id);
            requests.push_back({path, table.hash(*id), table.stat(*id).size,
                                (table.flags(*id) & workspace::file_node_only) != 0,
                                std::string(table.language(*id)), ticket.stop, live_.record(path)});
            tickets.push_back(std::move(ticket));
        } else if (live_.holds(path)) {
            removals.push_back(path);
        }
    }
    SettleReport report;
    const auto parsed_before = counters_.parsed.load();
    const auto reused_before = counters_.reused.load();
    const auto failed_before = counters_.failed.load();
    auto outcomes = run_extract_jobs(root_, requests, *options_.registry, lookup(), *options_.pool,
                                     counters_, &recent_trees_, options_.extract_fault);
    std::vector<std::shared_ptr<FileRecord>> upserts;
    for (std::size_t i = 0; i < outcomes.size(); ++i) {
        ExtractOutcome& outcome = outcomes[i];
        const std::string& path = requests[i].path;
        if (!outcome.problem.empty()) {
            log(core::LogLevel::warn, "'" + path + "': " + outcome.problem);
        }
        switch (outcome.kind) {
        case ExtractOutcome::Kind::source:
        case ExtractOutcome::Kind::config:
            if (ws_->generations().is_current(tickets[i])) {
                upserts.push_back(std::move(outcome.record));
            } else {
                forced_.insert(path); // superseded mid-flight: integrate the newer bytes later
            }
            break;
        case ExtractOutcome::Kind::cancelled:
            forced_.insert(path);
            break;
        case ExtractOutcome::Kind::no_language:
        case ExtractOutcome::Kind::vanished:
            if (live_.holds(path)) {
                removals.push_back(path);
            }
            break;
        }
    }
    report.parsed = counters_.parsed.load() - parsed_before;
    report.reused = counters_.reused.load() - reused_before;
    report.failed = counters_.failed.load() - failed_before;
    report.changed = upserts.size() + removals.size();
    if (report.changed != 0) {
        on_committer([&] { report.apply = live_.apply(upserts, removals); });
    }
    for (const std::string& problem : report.apply.problems) {
        log(core::LogLevel::warn, problem);
    }
    integrated_ = since.epoch;
    if (report.changed != 0) {
        ++epoch_;
        dirty_ = true;
    }
    publish(report.changed != 0);
    report.snapshot = snapshot();
    return report;
}

} // namespace ulsp::indexer
