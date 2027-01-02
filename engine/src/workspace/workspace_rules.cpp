// The half of Workspace that knows what decides: git's ignore rules, git's index, and
// what was left out because of them (docs/engine/config.md, "How a path is decided");
// and which directories no event will tell of.
#include "engine/core/error.hpp"
#include "engine/core/one_line.hpp"
#include "engine/workspace/workspace.hpp"
#include "workspace/dir_reader.hpp"
#include "workspace/git_rules.hpp"
#include "workspace/read_text.hpp"

#include <algorithm>
#include <filesystem>
#include <iterator>
#include <map>
#include <set>
#include <string_view>
#include <utility>

namespace ulsp::workspace {

std::string detail::prefix_for(const std::filesystem::path& root,
                               const std::optional<GitLayout>& git) {
    if (!git) {
        return {};
    }
    const std::string rel = root.lexically_relative(git->work_root).generic_string();
    return rel.empty() || rel == "." ? std::string() : rel + "/";
}

const IgnoreLayer* detail::layers_above(IgnoreTree& tree, const std::optional<GitLayout>& git,
                                        const GitEnv& env, std::string_view prefix) {
    const IgnoreLayer* top =
        git ? load_base_layers(tree, *git, env) : tree.adopt(std::make_unique<IgnoreLayer>());
    // `.gitignore` files between the git root and the workspace root apply too.
    for (std::size_t slash = 0; git && slash < prefix.size(); ++slash) {
        if (slash != 0 && prefix[slash - 1] != '/') {
            continue;
        }
        const std::string dir(prefix.substr(0, slash));
        if (auto text = read_git_rules(git->work_root, std::filesystem::path(dir) / ".gitignore")) {
            top = tree.adopt(
                std::make_unique<IgnoreLayer>(IgnoreLayer{top, IgnoreRules::parse(*text, dir)}));
        }
    }
    return top;
}

void Workspace::rebuild_ignores() {
    static_cast<void>(refresh_tracked()); // everything is walked again as it is
    auto tree = std::make_unique<IgnoreTree>();
    above_root_ = detail::layers_above(*tree, git_, git_env_, prefix_);
    ignores_ = std::move(tree);
}

std::optional<TrackedFiles> Workspace::refresh_tracked() {
    if (!git_) {
        return std::nullopt;
    }
    // git writes a new file and renames it: another inode, and another size whenever the
    // list of paths changed.
    std::optional<FileStat> stat;
    if (const auto found = detail::stat_path(git_index_path(*git_))) {
        if (const auto& entry = found.value()) {
            stat = entry->stat;
        }
    }
    if (tracked_read_ && stat == tracked_stat_) {
        return std::nullopt;
    }
    tracked_read_ = true;
    tracked_stat_ = stat;
    ++left_out_version_;
    try {
        TrackedFiles now = read_git_index(*git_);
        git_problem_.clear();
        return std::exchange(tracked_, std::move(now));
    } catch (const core::Error& e) {
        // The list read before stands, so nothing vanishes over one bad read; with none,
        // names alone decide. Reported either way (LeftOutReport::git_problem).
        git_problem_ = e.problem();
        return std::nullopt;
    }
}

void Workspace::follow_git_index() {
    if (const auto before = refresh_tracked(); before && decides_otherwise(*before)) {
        commit(watch::Batch{{}, {}, {""}, 0});
    }
}

bool Workspace::decides_otherwise(const TrackedFiles& before) const {
    if (!before.same_submodules(tracked_)) {
        return true;
    }
    // Most writes of the index change no path, and most new paths are files the watcher
    // reported already: only a tracked file that is not indexed, or one that is and is no
    // longer tracked, is worth a walk.
    const auto below_root = [this](std::string_view git_path) {
        return git_path.starts_with(prefix_) ? git_path.substr(prefix_.size()) : std::string_view();
    };
    std::size_t old = 0;
    std::size_t now = 0;
    while (old < before.size() || now < tracked_.size()) {
        const bool gone = now == tracked_.size() ||
                          (old < before.size() && before.path(old) < tracked_.path(now));
        const bool added = !gone && (old == before.size() || tracked_.path(now) < before.path(old));
        const std::string_view path = gone ? before.path(old) : tracked_.path(now);
        old += added ? 0U : 1U;
        now += gone ? 0U : 1U;
        const std::string_view rel = below_root(path);
        if (rel.empty() || gone == added) {
            continue;
        }
        if (config_->below_a_copy(path)) {
            return true; // how much it holds counts
        }
        const bool indexed = table_.find(rel).has_value();
        if (gone ? indexed : !indexed && !skipped_.contains(rel) && config_->wants_file(path)) {
            return true;
        }
    }
    return false;
}

bool Workspace::follow_config() {
    auto now = followed_.current();
    status_.config_refused = followed_.refusal();
    if (now == config_) {
        return false;
    }
    config_ = std::move(now);
    debouncer_.configure(config_->debounce());
    settings_moved_ = true;
    return true;
}

std::size_t Workspace::look_at_unwatched() {
    for (const std::string& dir : unwatched_) {
        debouncer_.add(dir, watch::ChangeKind::subtree, watch::Priority::background);
    }
    for (const std::string& dir : unlisted_) {
        debouncer_.add(dir, watch::ChangeKind::subtree, watch::Priority::background);
    }
    for (const auto& [path, why] : unread_) {
        if (detail::names_ignore_file(path)) { // it decides of what is in its directory again
            debouncer_.add(path.substr(0, path.rfind('/') + 1), watch::ChangeKind::subtree,
                           watch::Priority::background);
        } else {
            debouncer_.add(path, watch::ChangeKind::path, watch::Priority::background);
        }
    }
    return unwatched_.size();
}

void Workspace::look_everywhere() {
    debouncer_.add("", watch::ChangeKind::subtree, watch::Priority::background);
}

void Workspace::forget_unwatched(std::string_view dir) {
    auto it = unwatched_.lower_bound(dir);
    while (it != unwatched_.end() && it->starts_with(dir)) {
        it = unwatched_.erase(it);
    }
}

void Workspace::forget_unlisted(std::string_view dir) {
    std::erase_if(unlisted_, [&](const std::string& each) { return each.starts_with(dir); });
    std::erase_if(unread_, [&](const auto& each) { return each.first.starts_with(dir); });
    std::erase_if(status_.problems,
                  [&](const WalkProblem& each) { return each.path.starts_with(dir); });
}

const std::string* Workspace::unlisted_above(std::string_view path) const {
    // None is below another: the last one not after `path` is the only one that can be above it.
    const auto after = std::ranges::upper_bound(unlisted_, path);
    const bool below = after != unlisted_.begin() && path.starts_with(*std::prev(after));
    return below ? &*std::prev(after) : nullptr;
}

bool Workspace::stays_by_unread_rules(std::string_view path) const {
    const bool below = std::ranges::any_of(unread_, [&](const auto& each) {
        const std::string_view file = each.first;
        return detail::names_ignore_file(file) &&
               path.starts_with(file.substr(0, file.rfind('/') + 1)); // npos + 1 is 0
    });
    return below && table_.find(path) && known_rules_take(path);
}

std::vector<core::FileId> Workspace::kept_unlisted() const {
    if (unlisted_.empty()) {
        return {};
    }
    auto kept = table_.live_under(unlisted_);
    std::erase_if(kept, [&](core::FileId id) { return !known_rules_take(table_.path(id)); });
    return kept;
}

bool Workspace::known_rules_take(std::string_view path) const {
    const std::string git_path = prefix_ + std::string(path);
    const auto takes = [&](std::string_view at, bool is_dir) {
        const Decision known = config_->decide(nullptr, tracked_, at, is_dir);
        // A name alone says nothing while nobody knows whether git tracks what is in there.
        return known.verdict == Verdict::take ||
               (known.by == DecidedBy::name && !git_problem_.empty());
    };
    for (auto slash = git_path.find('/', prefix_.size()); slash != std::string::npos;
         slash = git_path.find('/', slash + 1)) {
        if (!takes(std::string_view(git_path).substr(0, slash), true)) {
            return false;
        }
    }
    return config_->wants_file(git_path) && takes(git_path, false);
}

std::vector<WalkProblem> Workspace::unread() const {
    std::vector<WalkProblem> out;
    for (const std::string& dir : unlisted_) {
        const auto why = std::ranges::find(status_.problems, dir, &WalkProblem::path);
        out.push_back({dir.empty() ? "./" : dir, why == status_.problems.end()
                                                     ? "it cannot be listed" // one of too many
                                                     : why->reason});
    }
    for (const auto& [path, why] : unread_) {
        out.push_back({path, why});
    }
    return out;
}

std::string_view Workspace::language(std::string_view path) const {
    return config_->language(prefix_ + std::string(path));
}

void Workspace::note_unread(const std::string& path, const std::string& why) {
    unread_.insert_or_assign(path, why);
    report({{path, why}});
}

void Workspace::forget_problem(const std::string& path) {
    unread_.erase(path);
    std::erase_if(status_.problems, [&](const WalkProblem& each) { return each.path == path; });
}

void Workspace::report(std::vector<WalkProblem> problems) {
    if (!status_.problems.empty() && !problems.empty()) {
        std::set<std::string_view> again;
        for (const WalkProblem& problem : problems) {
            again.insert(problem.path);
        }
        std::erase_if(status_.problems,
                      [&](const WalkProblem& each) { return again.contains(each.path); });
    }
    for (WalkProblem& problem : problems) {
        status_.problems.push_back(std::move(problem));
    }
    if (status_.problems.size() > max_problems) {
        status_.problems.erase(status_.problems.begin(),
                               status_.problems.end() - static_cast<std::ptrdiff_t>(max_problems));
    }
}

std::string_view Workspace::lost_events_advice() noexcept {
#if defined(__linux__)
    return "raise fs.inotify.max_queued_events, or exclude directories in ulsp.toml";
#else
    return "exclude directories in ulsp.toml so fewer are watched";
#endif
}

void Workspace::lost_events(std::string what) {
    ++status_.overflows;
    lost_events_ = std::move(what) + ". If it recurs: " + std::string(lost_events_advice());
    degrade(lost_events_);
}

void Workspace::degrade(std::string reason) {
    status_.watch = WorkspaceStatus::Watch::degraded;
    status_.degraded_reason = std::move(reason);
}

void Workspace::follow_coverage() {
    if (status_.watch_limit_reached == !unwatched_.empty()) {
        return;
    }
    status_.watch_limit_reached = !unwatched_.empty();
    if (status_.watch_limit_reached) {
        next_degraded_rescan_ = clock_.now() + degraded_rescan_interval;
        degrade("watch limit reached at '" + *unwatched_.begin() +
                "' (raise fs.inotify.max_user_watches, or exclude directories in "
                "ulsp.toml); rescanning every " +
                std::to_string(degraded_rescan_interval.count()) + " s");
        return;
    }
    next_degraded_rescan_.reset();
    status_.degraded_reason = lost_events_;
    if (lost_events_.empty()) {
        status_.watch = WorkspaceStatus::Watch::ok;
    }
}

void Workspace::note_left_out(std::string entry) {
    left_out_.insert(std::move(entry));
    ++left_out_version_;
}

void Workspace::forget_left_out(std::string_view path) {
    const std::size_t held = left_out_.size();
    if (const auto it = left_out_.find(path); it != left_out_.end()) {
        left_out_.erase(it);
    }
    // "" is the workspace: every entry is below it.
    const std::string below = path.empty() ? std::string() : std::string(path) + "/";
    for (auto it = left_out_.lower_bound(below); it != left_out_.end() && it->starts_with(below);) {
        it = left_out_.erase(it);
    }
    if (left_out_.size() != held) {
        ++left_out_version_;
    }
}

LeftOutReport Workspace::left_out(const IsSource& is_source) const {
    std::map<std::string, LeftOut> rows; // a `.gitattributes` pattern has many entries
    for (const std::string& entry : left_out_) {
        const bool is_dir = entry.ends_with('/');
        const std::string git_path = prefix_ + entry.substr(0, entry.size() - (is_dir ? 1 : 0));
        LeftOutRule rule = config_->left_out_rule(git_path, is_dir);
        const bool declared = !rule.attribute.empty();
        LeftOut& row = rows[declared ? rule.attribute : entry];
        // The repository chose both, and they are printed as ours.
        row.path = core::one_line(declared ? rule.attribute : entry);
        row.declared = declared;
        row.bring_back = core::one_line(std::move(rule.bring_back));
        const auto count = [&](std::string_view path) {
            ++row.tracked;
            row.source += is_source(path) ? 1U : 0U;
        };
        if (is_dir) {
            const TrackedFiles::Range in = tracked_.under(git_path);
            for (std::size_t i = in.begin; i < in.end; ++i) {
                count(tracked_.path(i));
            }
        } else if (tracked_.contains(git_path)) {
            count(git_path);
        }
    }
    LeftOutReport out{{}, git_problem_};
    for (auto& [name, row] : rows) {
        out.rows.push_back(std::move(row));
    }
    std::ranges::stable_sort(out.rows, std::ranges::greater{}, &LeftOut::source);
    return out;
}

} // namespace ulsp::workspace
