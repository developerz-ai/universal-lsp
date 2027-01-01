#include "engine/workspace/workspace.hpp"

#include "engine/core/error.hpp"
#include "engine/core/one_line.hpp"
#include "engine/workspace/defaults.hpp"
#include "workspace/dir_reader.hpp"
#include "workspace/git_rules.hpp"
#include "workspace/read_text.hpp"
#include "workspace/stored_names.hpp"

#include <algorithm>
#include <array>
#include <iterator>
#include <map>
#include <mutex>
#include <set>
#include <system_error>
#include <utility>

namespace ulsp::workspace {
namespace {

namespace fs = std::filesystem;

std::string parent_dir(std::string_view path) {
    if (path.ends_with('/')) {
        path.remove_suffix(1);
    }
    const std::size_t slash = path.rfind('/');
    return slash == std::string_view::npos ? std::string() : std::string(path.substr(0, slash + 1));
}

fs::path canonical_root(const fs::path& root) {
    std::error_code ec;
    fs::path canonical = fs::canonical(root, ec);
    if (ec || !fs::is_directory(canonical, ec)) {
        throw core::IoError("workspace::Workspace",
                            "workspace root '" + root.string() + "' is not a directory",
                            "pass an existing directory as the workspace root");
    }
    return canonical;
}

/// To one decimal, rounded up: a byte over the limit must not read as the limit.
std::string mebibytes(std::uint64_t bytes) {
    constexpr std::uint64_t mib = std::uint64_t{1} << 20;
    const std::uint64_t tenths = (bytes / mib * 10) + ((bytes % mib * 10 + mib - 1) / mib);
    return std::to_string(tenths / 10) + "." + std::to_string(tenths % 10) + " MiB";
}

/// Of directories with their trailing '/', those that are below no other; sorted.
void keep_outermost(std::vector<std::string>& dirs) {
    std::ranges::sort(dirs);
    std::vector<std::string> kept;
    for (std::string& dir : dirs) {
        if (kept.empty() || !dir.starts_with(kept.back())) {
            kept.push_back(std::move(dir));
        }
    }
    dirs = std::move(kept);
}

void throw_if_stopped(const std::stop_token& stop) {
    if (stop.stop_requested()) {
        throw core::Cancelled("workspace::Workspace", "stopped while reading the disk",
                              "none: the workspace is closing, its table is unchanged");
    }
}

} // namespace

std::string skip_reason(const SkippedFile& file) {
    if (file.kind == SkipKind::binary) {
        return "binary (a NUL byte in its first 8000 bytes)";
    }
    return mebibytes(file.stat.size) + " is over the " + mebibytes(max_index_bytes) +
           " index limit";
}

/// One commit's working set. Maps, not vectors: a path reached twice (an
/// event and a rescan of its directory) must be observed once.
struct Workspace::Scan {
    std::map<std::string, FileStat, std::less<>> candidates;
    std::set<std::string, std::less<>> gone;
    /// A file below one of these is a candidate, or gone. Sorted, none below another,
    /// once the walk begins.
    std::vector<std::string> subtrees;
    detail::StoredNames names;
};

Workspace::Workspace(const fs::path& root, core::BackgroundPool& pool, const core::Clock& clock,
                     std::unique_ptr<watch::Watcher> watcher, GitEnv git_env, FileTable seed,
                     std::stop_token stop)
    : root_(canonical_root(root)), pool_(pool), clock_(clock), stop_(std::move(stop)),
      watcher_(std::move(watcher)), git_env_(std::move(git_env)), git_(find_git_layout(root_)),
      prefix_(detail::prefix_for(root_, git_)), followed_(root_, prefix_),
      config_(followed_.current()), table_(std::move(seed)),
      debouncer_(config_->debounce(), clock_) {
    if (watcher_ == nullptr) {
        throw core::InvariantError("workspace::Workspace", "no watcher",
                                   "pass watch::make_native_watcher(root), or a fake in tests");
    }
    follow_clock();
    commit(watch::Batch{{}, {}, {""}, 0});
    const auto unread = std::ranges::find(status_.problems, "", &WalkProblem::path);
    if (table_.live_count() == 0 && unread != status_.problems.end()) {
        throw core::IoError("workspace::Workspace", unread->reason,
                            "make the directory readable, or raise the limit that the error names");
    }
}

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
    if (auto batch = debouncer_.take_due()) {
        take(std::move(batch));
    }
}

SettleResult Workspace::settle(std::optional<Epoch> since) {
    const Epoch from = since.value_or(log_.current());
    static_cast<void>(log_.since(from)); // validates a client-supplied epoch first
    follow_clock();
    watcher_->flush();
    events_.clear();
    watcher_->poll(std::chrono::milliseconds(0), events_);
    for (const watch::WatchEvent& event : events_) {
        feed(event);
    }
    take(debouncer_.flush());
    return log_.since(from);
}

void Workspace::take(std::optional<watch::Batch> batch) {
    if (follow_config()) { // every path is decided again
        batch = std::move(batch).value_or(watch::Batch{});
        batch->subtrees = {""};
    }
    if (batch) {
        commit(*batch);
    }
    follow_git_index(); // a `git add` alone is no event of the workspace's
}

void Workspace::set_interactive(const std::string& path, bool interactive) {
    if (!interactive) {
        interactive_.erase(path);
        return;
    }
    interactive_.insert(path);
    if (const auto id = table_.find(path)) {
        generations_.supersede(*id); // background work on it is already stale
    }
}

void Workspace::read_as(const std::string& path, core::Hash128 content) {
    if (const auto id = table_.find(path)) {
        table_.read_as(*id, content);
    }
}

void Workspace::feed(const watch::WatchEvent& event) {
    using Kind = watch::WatchEvent::Kind;
    switch (event.kind) {
    case Kind::overflow:
        lost_events("watcher lost events (queue overflow); rescanned the workspace");
        debouncer_.add("", watch::ChangeKind::subtree, watch::Priority::background);
        return;
    case Kind::subtree:
        if (event.lost) {
            lost_events("watcher lost events under '" + event.path + "'; rescanned it");
        }
        debouncer_.add(event.path, watch::ChangeKind::subtree, watch::Priority::background);
        return;
    case Kind::path:
        debouncer_.add(event.path, watch::ChangeKind::path,
                       interactive_.contains(event.path) ? watch::Priority::interactive
                                                         : watch::Priority::background);
        return;
    }
}

void Workspace::commit(const watch::Batch& batch) {
    const std::int64_t verified = wall_ns(); // before any stat: the racy-clean reference
    ++looks_;
    Scan scan;
    scan.subtrees = batch.subtrees;
    bool full = unlisted_above("") != nullptr ||
                std::find(scan.subtrees.begin(), scan.subtrees.end(), "") != scan.subtrees.end();
    for (const auto* paths : {&batch.interactive, &batch.background}) {
        for (const std::string& path : *paths) {
            // A changed ignore file re-decides every path below it: rescan all.
            full = full || detail::names_ignore_file(path);
            if (!full) {
                check_path(path, scan);
            }
        }
    }
    if (!full) {
        for (const std::string& dir : batch.subtrees) {
            static_cast<void>(scan.names.stat(root_, dir.substr(0, dir.size() - 1)));
        }
        const std::set<std::string>& elsewhere = scan.names.elsewhere();
        scan.subtrees.insert(scan.subtrees.end(), elsewhere.begin(), elsewhere.end());
        full = elsewhere.contains("");
    }
    if (full) {
        rebuild_ignores();
        scan = Scan{};
        scan.subtrees = {""};
        walk_into({{"", above_root_}}, scan);
        ++status_.full_rescans;
    } else {
        for (std::string& dir : scan.subtrees) {
            if (const std::string* above = unlisted_above(dir)) {
                dir = *above;
            }
        }
        keep_outermost(scan.subtrees);
        std::vector<WalkStart> starts;
        for (const std::string& dir : scan.subtrees) {
            const IgnoreLayer* parent = ignores_->layer_for_dir(prefix_ + parent_dir(dir));
            const auto info = scan.names.stat(root_, dir.substr(0, dir.size() - 1));
            const bool seen =
                info && info.value() && info.value()->kind == detail::EntryKind::directory;
            // One that cannot be looked at is walked, which says why and keeps what is known.
            const bool present = parent != nullptr && (seen || !info);
            const std::string path = dir.substr(0, dir.size() - 1);
            if (present && seen) {
                scan.gone.insert(path); // the file that was there before the directory
            }
            const Verdict verdict = present
                                        ? config_->verdict(parent, tracked_, prefix_ + path, true)
                                        : Verdict::ignored;
            forget_left_out(path);
            if (verdict == Verdict::left_out) {
                note_left_out(dir);
            }
            if (verdict == Verdict::left_out || verdict == Verdict::ignored) {
                forget_skipped(path);
                forget_unwatched(dir);
                forget_unlisted(dir);
                continue;
            }
            starts.push_back({dir, parent, verdict == Verdict::take_tracked});
        }
        walk_into(std::move(starts), scan);
    }
    const auto kept =
        unlisted_.empty() ? std::vector<core::FileId>{} : table_.live_under(unlisted_);
    for (const core::FileId id : table_.live_under(scan.subtrees)) {
        const std::string& path = table_.path(id);
        if (scan.candidates.contains(path) || std::ranges::binary_search(kept, id)) {
            continue;
        }
        if (stays_by_unread_rules(path)) {
            const auto info = scan.names.stat(root_, path);
            if (!info) {
                continue;
            }
            if (info.value() && info.value()->kind == detail::EntryKind::file) {
                scan.candidates.emplace(path, info.value()->stat);
                continue;
            }
        }
        scan.gone.insert(path);
    }

    std::vector<std::string> paths;
    std::vector<std::uint64_t> sizes;
    for (const auto& [path, stat] : scan.candidates) {
        scan.gone.erase(path);
        const auto id = table_.find(path);
        // A direct watcher event can carry a same-size edit within one timestamp tick.
        const bool watched_path = std::ranges::binary_search(batch.interactive, path) ||
                                  std::ranges::binary_search(batch.background, path);
        if (stat.size > max_index_bytes) {
            const auto old = skipped_.find(path);
            if (watched_path || old == skipped_.end() || old->second.kind != SkipKind::too_large ||
                old->second.stat != stat) {
                skip(path, SkippedFile{stat, SkipKind::too_large, verified}, scan);
            }
            continue;
        }
        // The binary it was is not read again on every rescan — under git's
        // racy-clean rule, as for an indexed file: a record made within moments
        // of the last write cannot tell a same-size rewrite apart.
        const auto skipped = skipped_.find(path);
        if (!watched_path && skipped != skipped_.end() && skipped->second.stat == stat &&
            proves(stat, skipped->second.verified_ns)) {
            continue;
        }
        if (watched_path || !id || !table_.unchanged(*id, stat) ||
            (settings_moved_ && table_.language(*id) != config_->language(prefix_ + path))) {
            paths.push_back(path);
            sizes.push_back(stat.size);
        }
    }
    const std::vector<ContentRead> reads = read_contents(root_, paths, sizes, pool_, stop_);
    throw_if_stopped(stop_);
    std::vector<ObservedFile> observed;
    for (std::size_t i = 0; i < paths.size(); ++i) {
        const std::string& path = paths[i];
        if (!reads[i].content) {
            const auto info = scan.names.stat(root_, path);
            if (info && !info.value()) {
                scan.gone.insert(path); // vanished between stat and read
            } else {
                note_unread(path, reads[i].problem);
            }
            continue;
        }
        const std::string git_path = prefix_ + path;
        const FileStat& stat = scan.candidates.find(path)->second;
        if (reads[i].content->binary) {
            skip(path, SkippedFile{stat, SkipKind::binary, verified}, scan);
            continue;
        }
        if (const auto it = skipped_.find(path); it != skipped_.end()) {
            drop_skip(it);
        }
        observed.push_back({path, stat, *reads[i].content, config_->language(git_path)});
    }
    const std::vector<std::string> gone(scan.gone.begin(), scan.gone.end());
    const TableDelta delta = table_.apply(std::move(observed), gone, verified);
    settings_moved_ = false; // each time they do, the whole workspace is in the batch
    std::vector<std::string> changed;
    for (const auto* ids : {&delta.added, &delta.modified, &delta.removed}) {
        for (const core::FileId id : *ids) {
            changed.push_back(table_.path(id));
        }
    }
    for (const Renamed& rename : delta.renamed) {
        changed.push_back(rename.from);
        changed.push_back(table_.path(rename.file));
    }
    for (const auto* ids : {&delta.modified, &delta.removed}) {
        for (const core::FileId id : *ids) {
            generations_.supersede(id);
        }
    }
    for (const Renamed& rename : delta.renamed) {
        generations_.supersede(rename.file);
    }
    log_.commit(std::move(changed));
}

void Workspace::check_path(const std::string& path, Scan& scan) {
    forget_problem(path);
    const auto info = scan.names.stat(root_, path);
    if (!info) {
        note_unread(path, info.error().problem());
        return;
    }
    const std::optional<detail::PathInfo>& present = info.value();
    if (!present) {
        forget_skipped(path);
        forget_left_out(path);
        scan.gone.insert(path);
        for (const core::FileId id : table_.live_under(std::array{path + "/"})) {
            scan.gone.insert(table_.path(id)); // a removed directory (backends that cannot tell)
        }
        return;
    }
    if (present->kind == detail::EntryKind::directory) {
        scan.subtrees.push_back(path + "/");
        return;
    }
    const IgnoreLayer* layer = ignores_->layer_for_dir(prefix_ + parent_dir(path));
    if (const std::string* above = unlisted_above(path); layer == nullptr && above != nullptr) {
        scan.subtrees.push_back(*above); // nobody read what is ignored in there
        return;
    }
    const std::string git_path = prefix_ + path;
    const Verdict verdict = layer == nullptr || present->kind != detail::EntryKind::file
                                ? Verdict::ignored
                                : config_->verdict(layer, tracked_, git_path, false);
    forget_left_out(path);
    if (verdict == Verdict::left_out) {
        note_left_out(path);
    }
    if ((verdict != Verdict::take || !config_->wants_file(git_path) || core::has_control(path)) &&
        !(present->kind == detail::EntryKind::file && stays_by_unread_rules(path))) {
        forget_skipped(path);
        scan.gone.insert(path);
        return;
    }
    scan.candidates.insert_or_assign(path, present->stat);
}

void Workspace::walk_into(std::vector<WalkStart> starts, Scan& scan) {
    // Watch, then list: a file created in between is listed or reported, never
    // neither. The walk calls this from pool threads; the watcher has one owner.
    std::mutex watching;
    const auto watch = [&](std::string_view listed) {
        const std::scoped_lock lock(watching);
        if (watcher_->add_directory(listed) == watch::AddResult::limit_reached) {
            unwatched_.emplace(listed);
        }
    };
    for (const WalkStart& start : starts) {
        forget_unwatched(start.dir);
        forget_unlisted(start.dir);
    }
    const WalkSpec spec{root_, prefix_, std::move(starts), config_.get(), &tracked_, watch};
    WalkResult result = walk(spec, pool_, stop_);
    follow_coverage();
    throw_if_stopped(stop_); // a stopped walk is partial: what it missed is not gone
    for (auto& layer : result.owned_layers) {
        ignores_->adopt(std::move(layer));
    }
    for (auto& [git_dir, layer] : result.layers) {
        ignores_->set_dir(std::move(git_dir), layer);
    }
    for (std::string& dir : result.unlisted) {
        const auto info = dir.empty() ? detail::stat_path(root_)
                                      : scan.names.stat(root_, dir.substr(0, dir.size() - 1));
        if (!info || (info.value() && info.value()->kind == detail::EntryKind::directory)) {
            unlisted_.push_back(std::move(dir)); // not one that went away under the walk
        }
    }
    keep_outermost(unlisted_);
    std::erase_if(result.problems, [this](const WalkProblem& each) {
        const std::string* above = unlisted_above(each.path);
        return above != nullptr && *above != each.path; // what is wrong with that says it
    });
    for (const WalkProblem& each : result.problems) {
        if (detail::names_ignore_file(each.path)) { // nobody knows what its rules bring back
            unread_.insert_or_assign(each.path, each.reason);
        }
    }
    for (WalkedFile& file : result.files) {
        scan.candidates.insert_or_assign(std::move(file.path), file.stat);
    }
    for (const auto& [dir, layer, tracked_only] : spec.starts) {
        // Drop the directory's stale file record and any skipped descendants not listed.
        const std::string_view path =
            dir.empty() ? std::string_view() : std::string_view(dir).substr(0, dir.size() - 1);
        forget_skipped(path, &scan);
        forget_left_out(path);
        if (dir.empty()) {
            status_.symlinks_skipped = result.symlinks_skipped;
        }
    }
    std::ranges::for_each(result.left_out,
                          [this](std::string& entry) { note_left_out(std::move(entry)); });
    report(std::move(result.problems));
}

void Workspace::skip(const std::string& path, SkippedFile file, Scan& scan) {
    if (const auto it = skipped_.find(path); it != skipped_.end()) {
        drop_skip(it);
    }
    ++(file.kind == SkipKind::binary ? status_.skipped_binary : status_.skipped_too_large);
    over_limit_version_ += file.kind == SkipKind::too_large ? 1U : 0U;
    skipped_.emplace(path, file);
    if (table_.find(path)) {
        scan.gone.insert(path); // it was indexed before it grew, or turned binary
    }
}

Workspace::SkipMap::iterator Workspace::drop_skip(SkipMap::iterator it) {
    over_limit_version_ += it->second.kind == SkipKind::too_large ? 1U : 0U;
    --(it->second.kind == SkipKind::binary ? status_.skipped_binary : status_.skipped_too_large);
    return skipped_.erase(it);
}

void Workspace::forget_skipped(std::string_view path, const Scan* seen) {
    if (const auto it = skipped_.find(path); it != skipped_.end()) {
        drop_skip(it); // gone, ignored, or a directory now
    }
    const std::string below = path.empty() ? std::string() : std::string(path) + "/";
    for (auto it = skipped_.lower_bound(below);
         it != skipped_.end() && it->first.starts_with(below);) {
        it = seen && seen->candidates.contains(it->first) ? std::next(it) : drop_skip(it);
    }
}

std::int64_t Workspace::wall_ns() const {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               clock_.wall_now().time_since_epoch())
        .count();
}

} // namespace ulsp::workspace
