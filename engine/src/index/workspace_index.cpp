#include "engine/index/workspace_index.hpp"

#include "engine/version.h"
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
      published_(live_.publish({})), committer_(*options_.pool) {
    if (options_.cache_dir) {
        cache::ensure_private_dir(*options_.cache_dir);
    }
    load();
}

WorkspaceIndex::~WorkspaceIndex() {
    try {
        checkpoint();
    } catch (const std::exception& e) {
        log(core::LogLevel::error, std::string("shutdown checkpoint failed: ") + e.what());
    }
}

template <class F>
void WorkspaceIndex::on_committer(F&& fn) {
    std::promise<void> done;
    auto finished = done.get_future();
    committer_.post([&fn, &done] {
        try {
            fn();
            done.set_value();
        } catch (...) {
            done.set_exception(std::current_exception());
        }
    });
    finished.get();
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
            auto reader = std::make_unique<cache::CheckpointReader>(*options_.cache_dir);
            if (reader->meta().root != root_.string()) {
                throw cache::CacheRejected("indexer::WorkspaceIndex",
                                           "checkpoint is of '" + reader->meta().root +
                                               "', not of '" + root_.string() + "'");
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
    body_ = std::move(reader);
}

void WorkspaceIndex::load_answers() {
    if (!body_) {
        return;
    }
    const auto reader = std::move(body_);
    const auto start = options_.clock->now();
    try {
        auto loaded = reader->load(base_ ? base_->lookup() : FactsLookup{});
        load_.decode = options_.clock->now() - start;
        adopt(std::move(loaded));
        load_.publish = options_.clock->now() - start - load_.decode;
    } catch (const core::Error& e) {
        // Checksums passed, yet the content disagrees with itself: discard it
        // all. Files the walk already matched against its table are re-read.
        load_.source = LoadReport::Source::none;
        load_.discarded = "checkpoint inconsistent: " + e.problem();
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
        const auto& id = record->extracted->facts.language;
        const auto* language = options_.registry->find(id);
        if (language == nullptr ||
            language->extractor_version() != record->extracted->key.extractor_version) {
            stale.insert(record->path);
            languages.insert(id);
        }
    }
    for (const std::string& path : loaded.missing_facts) {
        stale.insert(path);
    }
    RecordMap records;
    for (auto& record : loaded.state.records) {
        std::string path = record->path;
        records.emplace(std::move(path), std::move(record));
    }
    LiveIndex live(root_.string());
    live.adopt(std::move(records), std::move(loaded.graph), std::move(loaded.state.pagerank));
    forced_.insert(stale.begin(), stale.end());
    // Built before anything is committed: a graph that disagrees with its
    // records throws here and leaves this index untouched.
    auto first = live.publish(
        {epoch_, pending_paths(), ws_ != nullptr, ws_ ? ws_->files().live_count() : 0});
    on_committer([&] { live_ = std::move(live); });
    published_.publish(std::move(first));
    load_.bytes = loaded.bytes;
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
    on_committer([&] { published_.publish(live_.publish(std::move(status))); });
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
        load_answers(); // integrating needs the records and the graph
    }
    const workspace::FileTable& table = ws_->files();
    std::set<std::string, std::less<>> paths = std::move(forced_);
    forced_.clear();
    paths.insert(since.changed.begin(), since.changed.end());
    if (!since.complete) { // older than the change log: compare everything
        for (const auto& stored : table.stored()) {
            paths.insert(stored.path);
        }
        for (const auto& [path, record] : live_.records()) {
            paths.insert(path);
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
                                std::string(table.language(*id)), ticket.stop});
            tickets.push_back(std::move(ticket));
        } else if (live_.records().contains(path)) {
            removals.push_back(path);
        }
    }
    SettleReport report;
    const auto parsed_before = counters_.parsed.load();
    const auto reused_before = counters_.reused.load();
    auto outcomes =
        run_extract_jobs(root_, requests, *options_.registry, lookup(), *options_.pool, counters_);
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
            if (live_.records().contains(path)) {
                removals.push_back(path);
            }
            break;
        }
    }
    report.parsed = counters_.parsed.load() - parsed_before;
    report.reused = counters_.reused.load() - reused_before;
    report.changed = upserts.size() + removals.size();
    if (report.changed != 0) {
        on_committer([&] { report.apply = live_.apply(std::move(upserts), removals); });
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

std::optional<std::uint64_t> WorkspaceIndex::checkpoint() {
    if (!options_.cache_dir || !options_.write_cache || !dirty_) {
        return std::nullopt;
    }
    load_answers(); // a base-started index writes its own copy of the records
    cache::CheckpointState state;
    state.meta.engine_version = std::string(version_string());
    state.meta.root = root_.string();
    state.meta.epoch = epoch_;
    state.meta.sequence = sequence_ + 1;
    state.meta.complete = complete();
    state.meta.base_dir = base_ ? base_->dir().string() : std::string();
    for (const auto& language : options_.registry->languages()) {
        state.languages.emplace_back(std::string(language->id()), language->extractor_version());
    }
    state.files = ws_ ? ws_->files().stored() : seed_.stored();
    const graph_lite_graph* graph = nullptr;
    on_committer([&] {
        for (const auto& [path, record] : live_.records()) {
            state.records.push_back(record);
            for (const auto node : record->def_nodes) {
                if (const float score = live_.pagerank(node); score != 0.0F) {
                    state.pagerank.emplace(node, score);
                }
            }
        }
        graph = live_.graph();
    });
    // The I/O runs here, on the owner thread: the committer only applies on
    // this thread's behalf, so the graph cannot change until this returns,
    // and a disk failure surfaces where the caller can handle it.
    const cache::Written written =
        cache::write_checkpoint(*options_.cache_dir, std::move(state), graph,
                                base_ ? base_->lookup() : FactsLookup{}, options_.checkpoint_fault);
    sequence_ = written.sequence;
    dirty_ = false;
    last_checkpoint_ = options_.clock->now();
    return written.bytes;
}

std::optional<std::uint64_t> WorkspaceIndex::maybe_checkpoint() {
    if (!dirty_ ||
        (last_checkpoint_ && options_.clock->now() - *last_checkpoint_ < checkpoint_interval)) {
        return std::nullopt;
    }
    return checkpoint();
}

} // namespace ulsp::indexer
