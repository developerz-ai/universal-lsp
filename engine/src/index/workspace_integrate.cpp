// WorkspaceIndex's integration: from the files that changed to a published
// snapshot, and what happens when the cache it started from turns out
// undecodable part way. See docs/engine/cache.md.
#include "engine/cache/byte_codec.hpp"
#include "engine/cache/facts_parts.hpp"
#include "engine/core/error.hpp"
#include "engine/index/workspace_index.hpp"

#include <algorithm>
#include <iterator>
#include <optional>
#include <stop_token>
#include <utility>

namespace ulsp::indexer {

using PathSet = std::set<std::string, std::less<>>;

void WorkspaceIndex::discard_cache(const std::string& why, bool keep_base) {
    log(core::LogLevel::warn, "discarding the cached index, rebuilding from source: " + why);
    ++discards_;
    call_off();
    if (prefetch_.valid()) {
        prefetch_.wait(); // it reads body_
        prefetch_ = {};
    }
    body_.reset();
    needs_body_ = false;
    load_.source = LoadReport::Source::none;
    load_.discarded = why;
    const bool answered = !snapshot()->files().empty();
    committer_.run([&](Committer& committer) {
        committer = {.live = LiveIndex(root_.string(), options_.registry)};
    });
    replaced_ += held_.records().size();
    held_ = {};
    reuse_.clear();
    parts_taken_up_ = true; // the rebuild reads nothing of this cache
    segments_.clear();
    packs_ = {};
    if (!keep_base) {
        base_.reset();
    }
    health_ = std::make_shared<DecodeHealth>();
    cache_complete_ = false;
    last_checkpoint_.reset();
    dirty_ = false; // nothing to write until a file is integrated
    seed_ = {};
    if (ws_) {
        for (const auto& stored : ws_->files().stored()) {
            pending_.insert(stored.path);
        }
    }
    if (own_checkpoint_ && options_.cache_dir && options_.write_cache) {
        // Now, not with the next checkpoint: a process that ends before it must
        // not leave this one to be opened again.
        try {
            cache::discard_checkpoint(*options_.cache_dir, *own_checkpoint_);
        } catch (const core::IoError& e) {
            log(core::LogLevel::warn, "the discarded index stays on disk: " + e.problem());
        }
    }
    own_checkpoint_.reset();
    if (answered) {
        ++epoch_;
        publish(true);
    }
}

void WorkspaceIndex::call_off() {
    stop_preparing_.request_stop();
    committer_live_ = false;
    if (!checkpointing()) {
        return;
    }
    overtake_checkpoint();
    try {
        end_checkpoint(); // past reading the committer it cannot be stopped
    } catch (const core::Cancelled&) {
        return; // as asked
    } catch (const std::exception& e) {
        log(core::LogLevel::warn, std::string("the checkpoint under way failed: ") + e.what());
    }
}

ApplyStats WorkspaceIndex::commit(const std::vector<std::shared_ptr<FileRecord>>& upserts,
                                  const std::vector<std::string>& removals) {
    overtake_checkpoint();
    committer_live_ = true;
    ApplyStats stats;
    auto model = committer_.run([&](Committer& committer) {
        stats = committer.live.apply(upserts, removals);
        return committer.live.model();
    });
    held_.commit(std::move(model), upserts, removals);
    replaced_ += stats.compacted ? held_.records().size() : upserts.size() + removals.size();
    return stats;
}

void WorkspaceIndex::discard_rejected() {
    if (health_->rejected()) {
        discard_cache("an entry that passed its checksum cannot be decoded: " + health_->why());
    }
}

SettleReport WorkspaceIndex::integrate(const PathSet* only) {
    discard_rejected();
    try {
        return integrate_pending(only);
    } catch (const cache::CacheRejected& e) {
        discard_cache("an entry that passed its checksum cannot be decoded: " + e.problem());
    }
    return integrate_pending(only); // from source alone: no cache left to reject
}

SettleReport WorkspaceIndex::integrate_pending(const PathSet* only) {
    if (needs_body_) {
        load_answers(); // may queue stale files
    }
    static_cast<void>(ws_->settle(absorbed_));
    absorb();
    if (!pending_.empty()) {
        load_answers(); // integrating needs the records and the resolutions
    }
    PathSet paths = take_pending(only);
    try {
        return integrate_files(paths);
    } catch (...) {
        pending_.merge(paths);
        throw;
    }
}

PathSet WorkspaceIndex::take_pending(const PathSet* only) {
    if (only == nullptr && ws_->deferred_reads().empty()) {
        return std::exchange(pending_, {});
    }
    PathSet paths; // demand: the rest stays pending, integrated later
    const auto& wanted = only == nullptr ? pending_ : *only;
    for (auto it = wanted.begin(); it != wanted.end();) {
        const auto& path = *it++;
        if (!ws_->deferred_reads().contains(path)) {
            paths.insert(pending_.extract(path));
        }
    }
    return paths;
}

PathSet WorkspaceIndex::runnable_pending() const {
    PathSet runnable = pending_;
    if (ws_) {
        for (const auto& path : ws_->deferred_reads()) {
            runnable.erase(path);
        }
    }
    return runnable;
}

void WorkspaceIndex::publish_since(workspace::Epoch before) {
    if (ws_->epoch() != before || ws_->left_out_version() != left_out_version_ ||
        snapshot()->status().config != ws_->shared_config() || ws_->proofs() != proofs_ ||
        std::ranges::any_of(ws_->deferred_reads(),
                            [this](const auto& path) { return !pending_.contains(path); })) {
        publish(false);
    }
}

void WorkspaceIndex::take_up_parts(const std::filesystem::path& cache_dir) {
    if (std::exchange(parts_taken_up_, true) || !options_.load_cache) {
        return;
    }
    std::size_t files = 0;
    for (const std::string& name : cache::unnamed_segments(cache_dir, segments_)) {
        try {
            cache::FactsPart part = cache::read_part(cache_dir, name);
            for (auto& facts : part.facts) {
                files += reuse_.try_emplace(facts->key, std::move(facts)).second ? 1U : 0U;
            }
            segments_.push_back(std::move(part.segment));
        } catch (const cache::CacheRejected& e) {
            log(core::LogLevel::warn, "not used, its files are extracted again: " + e.problem());
        }
    }
    if (files != 0) {
        log(core::LogLevel::info, "going on from an index that was not finished: the facts of " +
                                      std::to_string(files) + " files are there");
    }
}

std::vector<ExtractOutcome>
WorkspaceIndex::extract_bulk(const std::vector<ExtractRequest>& requests) {
    std::optional<cache::FactsParts> parts;
    if (options_.cache_dir && options_.write_cache) {
        take_up_parts(*options_.cache_dir);
        parts.emplace(*options_.cache_dir, options_.checkpoint_fault,
                      [this](const std::string& why) { log(core::LogLevel::warn, why); });
    }
    ExtractSink keep;
    if (parts) {
        keep = [&parts](const std::shared_ptr<const Extracted>& facts, std::uint64_t source) {
            parts->add(facts, source);
        };
    }
    auto outcomes = run_extract_jobs(root_, requests, *options_.registry, lookup(),
                                     *options_.bulk_pool, counters_, &recent_trees_,
                                     options_.extract_fault, options_.progress, keep);
    if (parts) {
        for (cache::FactsSegment& segment : parts->finish()) {
            segments_.push_back(std::move(segment));
        }
    }
    return outcomes;
}

void WorkspaceIndex::add_request(Batch& batch, const std::string& path, core::FileId file) {
    const workspace::FileTable& table = ws_->files();
    core::JobTicket ticket = ws_->generations().begin(file);
    const RecordPtr held = held_.record(path);
    auto included = included_.language(path);
    if (included.empty() && held != nullptr) {
        included = included_.kept(*held);
    }
    batch.requests.push_back({.path = path,
                              .content = table.hash(file),
                              .size = table.stat(file).size,
                              .node_only = (table.flags(file) & workspace::file_node_only) != 0,
                              .language = std::string(table.language(file)),
                              .stop = ticket.stop,
                              .edit = held != nullptr,
                              .included = std::move(included),
                              .require_revision = true});
    batch.tickets.push_back(std::move(ticket));
}

void WorkspaceIndex::extract(Batch& batch) {
    // Closing supersedes the whole batch: a running job sees its ticket's
    // token fire, a queued one returns at its first check.
    const std::stop_callback on_close(options_.stop, [&] {
        for (const core::JobTicket& ticket : batch.tickets) {
            ws_->generations().supersede(ticket.file);
        }
    });
    batch.outcomes = batch.requests.size() > bulk_batch
                         ? extract_bulk(batch.requests)
                         : run_extract_jobs(root_, batch.requests, *options_.registry, lookup(),
                                            *options_.pool, counters_, &recent_trees_,
                                            options_.extract_fault, options_.progress);
}

void WorkspaceIndex::extract_included(Batch& batch) {
    PathSet read;
    for (std::size_t first = 0; first < batch.outcomes.size() && !options_.stop.stop_requested();) {
        std::vector<RecordPtr> records;
        for (; first < batch.outcomes.size(); ++first) {
            const auto kind = batch.outcomes[first].kind;
            if (kind != ExtractOutcome::Kind::no_language) {
                read.insert(batch.requests[first].path);
            }
            if (kind == ExtractOutcome::Kind::source) {
                records.push_back(batch.outcomes[first].record);
            }
        }
        Batch more;
        for (const std::string& path : included_.add(records, ws_->files())) {
            const auto file = ws_->files().find(path);
            if (file && !held_.holds(path) && !ws_->deferred_reads().contains(path) &&
                read.insert(path).second) {
                add_request(more, path, *file);
            }
        }
        if (more.requests.empty()) {
            return;
        }
        extract(more);
        std::ranges::move(more.requests, std::back_inserter(batch.requests));
        std::ranges::move(more.tickets, std::back_inserter(batch.tickets));
        std::ranges::move(more.outcomes, std::back_inserter(batch.outcomes));
    }
}

SettleReport WorkspaceIndex::integrate_files(const PathSet& paths) {
    const workspace::FileTable& table = ws_->files();
    Batch batch;
    std::vector<std::string> removals;
    for (const std::string& path : paths) {
        const auto id = table.find(path);
        if (id && table.live(*id)) {
            add_request(batch, path, *id);
        } else if (held_.holds(path)) {
            removals.push_back(path);
        }
    }
    SettleReport report;
    const auto parsed_before = counters_.parsed.load();
    const auto reused_before = counters_.reused.load();
    const auto failed_before = counters_.failed.load();
    extract(batch);
    extract_included(batch);
    if (options_.stop.stop_requested()) {
        throw core::Cancelled("indexer::WorkspaceIndex", "stopped while integrating files",
                              "none: the index is closing, the files stay pending");
    }
    std::vector<std::shared_ptr<FileRecord>> upserts;
    for (std::size_t i = 0; i < batch.outcomes.size(); ++i) {
        ExtractOutcome& outcome = batch.outcomes[i];
        const std::string& path = batch.requests[i].path;
        if (outcome.kind != ExtractOutcome::Kind::unstable &&
            outcome.kind != ExtractOutcome::Kind::vanished && !outcome.problem.empty()) {
            log(core::LogLevel::warn, "'" + path + "': " + outcome.problem);
        }
        switch (outcome.kind) {
        case ExtractOutcome::Kind::source:
        case ExtractOutcome::Kind::config:
            if (ws_->generations().is_current(batch.tickets[i])) {
                upserts.push_back(std::move(outcome.record));
            } else {
                pending_.insert(path); // superseded mid-flight: integrate the newer bytes later
            }
            break;
        case ExtractOutcome::Kind::cancelled:
            pending_.insert(path);
            break;
        case ExtractOutcome::Kind::unstable:
        case ExtractOutcome::Kind::vanished:
            // The next stat/hash pass owns deletion and reports stable I/O refusals.
            ws_->defer_read(path);
            pending_.insert(path);
            break;
        case ExtractOutcome::Kind::no_language:
            if (held_.holds(path)) {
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
        report.apply = commit(upserts, removals);
    }
    for (const auto& problem : report.apply.problems) {
        log(core::LogLevel::warn, problem.what);
    }
    if (report.changed != 0) {
        ++epoch_;
    }
    // Also for a `bun.lock`, of which nothing is indexed: a table that was not written back has it
    // as it was, and every process after this one finds it changed again.
    dirty_ = dirty_ || !paths.empty();
    if (pending_.empty()) {
        reuse_.clear(); // the records have what they needed of it
    }
    publish(report.changed != 0);
    report.snapshot = snapshot();
    return report;
}

} // namespace ulsp::indexer
