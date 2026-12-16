// WorkspaceIndex's integration: from the files that changed to a published
// snapshot, and what happens when the cache it started from turns out
// undecodable part way. See docs/engine/cache.md.
#include "engine/cache/byte_codec.hpp"
#include "engine/core/error.hpp"
#include "engine/index/workspace_index.hpp"

#include <algorithm>
#include <stop_token>
#include <system_error>
#include <utility>

namespace ulsp::indexer {

using PathSet = std::set<std::string, std::less<>>;

void WorkspaceIndex::discard_cache(const std::string& why, bool keep_base) {
    log(core::LogLevel::warn, "discarding the cached index, rebuilding from source: " + why);
    ++discards_;
    if (prefetch_.valid()) {
        prefetch_.wait(); // it reads body_
        prefetch_ = {};
    }
    body_.reset();
    needs_body_ = false;
    load_.source = LoadReport::Source::none;
    load_.discarded = why;
    const bool answered = !live_.records().empty();
    on_committer([&] { live_ = LiveIndex(root_.string()); });
    reuse_.clear();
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
            forced_.insert(stored.path);
        }
    }
    if (options_.cache_dir && options_.write_cache) {
        // Now, not with the next checkpoint: a process that ends before it must
        // not leave this one to be opened again.
        std::error_code ec;
        std::filesystem::remove(*options_.cache_dir / cache::index_file, ec);
        if (ec) {
            log(core::LogLevel::warn, "cannot remove the discarded index: " + ec.message());
        }
    }
    if (answered) {
        ++epoch_;
        publish(true);
    }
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
        load_answers(); // may queue stale files into forced_
    }
    const workspace::SettleResult since = ws_->settle(integrated_);
    if (!since.changed.empty() || !since.complete || !forced_.empty()) {
        load_answers(); // integrating needs the records and the resolutions
    }
    const PathSet paths = take_pending(since, only);
    try {
        return integrate_files(paths, since.epoch);
    } catch (...) {
        forced_.insert(paths.begin(), paths.end());
        throw;
    }
}

PathSet WorkspaceIndex::take_pending(const workspace::SettleResult& since, const PathSet* only) {
    PathSet paths = std::move(forced_);
    forced_.clear();
    paths.insert(since.changed.begin(), since.changed.end());
    if (!since.complete) { // older than the change log: compare everything
        for (const auto& stored : ws_->files().stored()) {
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
    return paths;
}

SettleReport WorkspaceIndex::integrate_files(const PathSet& paths, workspace::Epoch upto) {
    const workspace::FileTable& table = ws_->files();
    std::vector<ExtractRequest> requests;
    std::vector<core::JobTicket> tickets;
    std::vector<std::string> removals;
    for (const std::string& path : paths) {
        const auto id = table.find(path);
        if (id && table.live(*id)) {
            core::JobTicket ticket = ws_->generations().begin(*id);
            requests.push_back({path, table.hash(*id), table.stat(*id).size,
                                (table.flags(*id) & workspace::file_node_only) != 0,
                                std::string(table.language(*id)), ticket.stop, live_.holds(path)});
            tickets.push_back(std::move(ticket));
        } else if (live_.holds(path)) {
            removals.push_back(path);
        }
    }
    SettleReport report;
    const auto parsed_before = counters_.parsed.load();
    const auto reused_before = counters_.reused.load();
    const auto failed_before = counters_.failed.load();
    std::vector<ExtractOutcome> outcomes;
    {
        // Closing supersedes the whole batch: a running job sees its ticket's
        // token fire, a queued one returns at its first check.
        const std::stop_callback on_close(options_.stop, [&] {
            for (const core::JobTicket& ticket : tickets) {
                ws_->generations().supersede(ticket.file);
            }
        });
        outcomes = run_extract_jobs(root_, requests, *options_.registry, lookup(), *options_.pool,
                                    counters_, &recent_trees_, options_.extract_fault);
    }
    if (options_.stop.stop_requested()) {
        throw core::Cancelled("indexer::WorkspaceIndex", "stopped while integrating files",
                              "none: the index is closing, the files stay pending");
    }
    std::vector<std::shared_ptr<FileRecord>> upserts;
    for (std::size_t i = 0; i < outcomes.size(); ++i) {
        ExtractOutcome& outcome = outcomes[i];
        const std::string& path = requests[i].path;
        if (!outcome.problem.empty()) {
            log(core::LogLevel::warn, "'" + path + "': " + outcome.problem);
        }
        if (outcome.kind != ExtractOutcome::Kind::cancelled) {
            const core::Hash128 read = outcome.record ? outcome.record->content : outcome.read;
            if (read != requests[i].content) {
                // Caught mid-write. Its event is still to come, and must not find
                // the table holding the very bytes the writer puts back.
                ws_->read_as(path, read);
                dirty_ = true;
            }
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
    integrated_ = upto;
    if (report.changed != 0) {
        ++epoch_;
        dirty_ = true;
    }
    publish(report.changed != 0);
    report.snapshot = snapshot();
    return report;
}

} // namespace ulsp::indexer
