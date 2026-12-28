// What the host thread tells every other: the snapshot answers come from, the
// status, what a request that is cut short has to say, the heap it takes.
#include "engine/core/count.hpp"
#include "engine/session/memory_budget.hpp"
#include "engine/session/workspace_host.hpp"
#include "session/host_impl.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::session {

void WorkspaceHost::doing(std::string what) {
    const std::scoped_lock lock(status_mutex_);
    backlog_.doing = std::move(what);
}

void WorkspaceHost::catch_up(const Looked& looked, std::size_t unwatched) {
    doing(unwatched == 0 ? "reading what changed on disk"
                         : "looking at " + std::to_string(unwatched) +
                               (unwatched == 1 ? " directory" : " directories") +
                               " without a watch (the watch limit is reached; `status` says how "
                               "to raise it)");
    loaded_->index->catch_up();
    publish_status();
    looked->store(true); // after it: whoever sees this set sees that count too
}

void WorkspaceHost::when_complete(const std::shared_ptr<const Listener>& then) {
    const std::scoped_lock lock(status_mutex_);
    std::erase_if(listeners_, [&](const auto& held) {
        const auto listener = held.lock();
        return listener == nullptr || listener == then; // a folder that comes again
    });
    listeners_.push_back(then);
}

std::string WorkspaceHost::config_problem() const {
    const auto* ws = loaded_ && loaded_->index ? loaded_->index->workspace() : nullptr;
    if (ws == nullptr) {
        return {};
    }
    const auto& refused = ws->status().config_refused;
    return refused ? refused->problem + " (fix: " + refused->fix + ")" : std::string();
}

WatchHealth WorkspaceHost::watch_health() const {
    return watch_health_of(loaded_ && loaded_->index ? loaded_->index->workspace() : nullptr);
}

/// The estimate reads every file's record: again once the index is another size, not
/// at every save.
void WorkspaceHost::estimate_memory(const indexer::IndexSnapshot& snap) {
    const std::size_t symbols = snap.symbol_count();
    const std::size_t before = loaded_->estimated_symbols;
    const std::size_t moved = symbols > before ? symbols - before : before - symbols;
    const bool live = loaded_->index->live();
    if (memory_.load() != 0 && live == loaded_->estimated_live && moved * 100 <= before) {
        return;
    }
    loaded_->estimated_symbols = symbols;
    loaded_->estimated_live = live;
    memory_.store(estimate_bytes(snap, live));
}

void WorkspaceHost::log_progress(const HostStatus& next, std::size_t symbols) {
    const auto now = options_.clock->now();
    if (!next.complete) {
        loaded_->behind_since = loaded_->behind_since.value_or(now);
        loaded_->most_behind = std::max(loaded_->most_behind, next.files_pending);
        return;
    }
    const auto since = std::exchange(loaded_->behind_since, std::nullopt).value_or(now);
    const std::size_t read = std::exchange(loaded_->most_behind, 0);
    const bool first = !std::exchange(loaded_->told_whole, true);
    if (!first && read <= options_.integrate_all_below) {
        return;
    }
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - since);
    const std::string took = std::to_string(ms.count()) + " ms";
    const std::string size =
        core::counted(next.files_done, "file") + ", " + core::counted(symbols, "symbol");
    log(core::LogLevel::info, first ? "the index is whole, after " + took + ": " + size + "; " +
                                          core::counted(read, "file was", "files were") +
                                          " read for it"
                                    : "caught up with " + core::counted(read, "changed file") +
                                          " in " + took + ": " + size);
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
        estimate_memory(*snap);
        log_progress(next, snap->symbol_count());
        state_.store(next.complete ? HostState::warm : HostState::indexing);
        try {
            changes_.record(snap);
        } catch (const core::Error& e) {
            // The history restarted there. Nothing else here may throw: this runs
            // on the host thread, also to report another failure.
            log(core::LogLevel::warn, std::string("change history restarted: ") + e.what());
        }
    }
    Backlog behind;
    if (next.files_pending != 0) {
        behind.doing = (loaded_->index->preparing() ? "loading the code graph, then " : "") +
                       ("indexing " + std::to_string(next.files_pending)) +
                       (next.files_pending == 1 ? " file" : " files");
        const auto& pending = loaded_->index->pending();
        behind.files.assign(pending.begin(),
                            std::next(pending.begin(), static_cast<std::ptrdiff_t>(std::min(
                                                           pending.size(), Backlog::listed))));
    }
    next.watch = watch_health();
    if (next.watch.degraded && next.watch.reason != logged_watch_reason_) {
        logged_watch_reason_ = next.watch.reason;
        log(core::LogLevel::warn,
            "file watching is degraded, the index may lag the disk: " + next.watch.reason);
    }
    if (problem.empty()) {
        problem = config_problem();
        if (!problem.empty() && problem != status_.problem) { // this thread alone writes it
            log(core::LogLevel::warn, problem);
        }
    }
    std::vector<std::shared_ptr<const Listener>> told;
    {
        const std::scoped_lock lock(status_mutex_);
        // One who was cut short waits for this as for a first index.
        if (next.complete &&
            (cut_since_.exchange(false) || latest_ == nullptr || !status_.complete)) {
            for (const auto& held : listeners_) {
                told.push_back(held.lock());
            }
        }
        next.root = status_.root;
        next.cache_dir = status_.cache_dir;
        next.problem = std::move(problem);
        status_ = std::move(next);
        backlog_ = std::move(behind);
        if (snap) {
            latest_ = std::move(snap);
        }
    }
    for (const auto& listener : told) {
        if (listener != nullptr) {
            (*listener)();
        }
    }
}

} // namespace ulsp::session
