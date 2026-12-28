// What a stat proves of a file that was read within moments of being saved: nothing, until
// the file is looked at once more (FileTable::take_due). An agent's edits are all such files,
// and each would be opened by every scan for a name from then on (engine/src/index/known_words.hpp)
// and read again by every process that starts from the cache.
#include "engine/core/error.hpp"
#include "engine/workspace/workspace.hpp"
#include "workspace/dir_reader.hpp"

#include <algorithm>
#include <chrono>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::workspace {
namespace {

/// One batch: a request that comes in waits for it.
constexpr std::size_t most_files = 64;
constexpr std::uint64_t most_bytes = 4U << 20U;

/// Two clocks read one after the other are never exactly as far apart as before. To take that
/// for a clock set back would do no harm, only cost a pass over the table.
constexpr std::int64_t clock_jitter_ns = 1'000'000;

} // namespace

void Workspace::pump(std::chrono::milliseconds max_wait) {
    follow_clock();
    const auto now = clock_.now();
    if (next_degraded_rescan_ && now >= *next_degraded_rescan_) {
        look_at_unwatched();
        next_degraded_rescan_ = now + degraded_rescan_interval;
    }
    auto wait = max_wait;
    if (const auto due = debouncer_.due()) {
        const auto until_due = std::chrono::ceil<std::chrono::milliseconds>(*due - now);
        wait = std::clamp(until_due, std::chrono::milliseconds(0), max_wait);
    }
    events_.clear();
    watcher_->poll(wait, events_);
    for (const watch::WatchEvent& event : events_) {
        feed(event);
    }
    if (auto batch = with_read_retries(debouncer_.take_due())) {
        take(std::move(batch));
    }
}

void Workspace::defer_read(const std::string& path) {
    deferred_reads_.insert(path);
}

std::optional<watch::Batch> Workspace::with_read_retries(std::optional<watch::Batch> batch) const {
    if (deferred_reads_.empty()) {
        return batch;
    }
    if (!batch) {
        batch.emplace();
    }
    auto path = deferred_reads_.upper_bound(retry_after_);
    const auto count = std::min(most_files, deferred_reads_.size());
    for (std::size_t i = 0; i < count; ++i, ++path) {
        if (path == deferred_reads_.end()) {
            path = deferred_reads_.begin();
        }
        if (!std::ranges::binary_search(batch->interactive, *path)) {
            batch->background.push_back(*path);
        }
    }
    std::ranges::sort(batch->background);
    batch->background.erase(std::unique(batch->background.begin(), batch->background.end()),
                            batch->background.end());
    return batch;
}

std::size_t Workspace::look_again() {
    follow_clock();
    const std::int64_t now = wall_ns(); // before any stat, as in `commit`
    const auto due = table_.take_due(now, most_files, most_bytes);
    if (due.empty()) {
        // Who reads the signatures copies them all: once, after the last batch.
        proofs_ += std::exchange(proven_, false) ? 1U : 0U;
        return 0;
    }
    const auto root = detail::RootHandle::open(root_);
    if (!root) {
        return 0; // gone: the next walk says so
    }
    std::vector<core::FileId> files;
    std::vector<std::string> paths;
    std::vector<std::uint64_t> sizes;
    for (const core::FileId file : due) {
        const std::string& path = table_.path(file);
        if (deferred_reads_.contains(path)) {
            continue; // the retry batch owns this path now
        }
        const auto found = detail::stat_in(root.value(), path);
        bool same = false;
        if (found) {
            const auto& there = found.value();
            same = there && there->stat == table_.stat(file);
        }
        if (same) {
            files.push_back(file);
            paths.push_back(path);
            sizes.push_back(table_.stat(file).size);
        } else {
            feed({watch::WatchEvent::Kind::path, path});
        }
    }
    const auto reads = read_contents(root_, paths, sizes, pool_, stop_, true);
    if (stop_.stop_requested()) {
        throw core::Cancelled("workspace::Workspace", "stopped while looking at files again",
                              "none: the workspace is closing, its table is unchanged");
    }
    for (std::size_t i = 0; i < files.size(); ++i) {
        const auto& read = reads[i];
        if (read.unstable || (read.revision && *read.revision != table_.stat(files[i]))) {
            defer_read(paths[i]);
        } else if (read.revision && read.content && read.content->hash == table_.hash(files[i])) {
            table_.confirm(files[i], now);
            proven_ = true;
        } else {
            feed({watch::WatchEvent::Kind::path, paths[i]});
        }
    }
    return due.size();
}

void Workspace::follow_clock() {
    const std::int64_t wall = wall_ns();
    const std::int64_t steady =
        std::chrono::duration_cast<std::chrono::nanoseconds>(clock_.now().time_since_epoch())
            .count();
    const Clocks here{steady, wall - steady};
    const auto before = std::exchange(clocks_, here);
    std::optional<std::int64_t> set_back_to;
    if (!before && table_.last_verified() > wall) {
        set_back_to = never_verified; // before this process, nobody knows how far
    } else if (before && here.lead_ns + clock_jitter_ns < before->lead_ns) {
        // At some moment since the last look at it, and not further back than in the first.
        set_back_to = before->steady_ns + here.lead_ns;
    }
    if (set_back_to) {
        proofs_ += table_.doubt(*set_back_to) ? 1U : 0U;
        for (auto& [path, file] : skipped_) {
            file.verified_ns = never_verified;
        }
    }
}

} // namespace ulsp::workspace
