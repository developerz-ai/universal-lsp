// Which writes inside `.git/` mean "look at the whole tree again".
//
// A checkout, rebase, merge, pull or hard reset rewrites hundreds of files and
// moves HEAD; an edit of `info/exclude` or of `config` (core.excludesFile)
// re-decides what is ignored. Each is ONE rescan of the workspace — a stat walk
// with the ignore rules read again — not one check per changed file. Every
// backend reports them as a `subtree` event for the root, which also swallows
// the storm's per-file events in the debouncer.
//
// `index` is deliberately absent: `git add`, `git status` and `git commit`
// rewrite it without touching a single work-tree file, and an agent runs
// those between every edit. Refs are absent for the same reason (a commit
// moves one). Everything else under `.git/` is git's own state: dropped.
#ifndef ULSP_ENGINE_WATCH_VCS_STATE_HPP
#define ULSP_ENGINE_WATCH_VCS_STATE_HPP

#include <string_view>

namespace ulsp::watch {

/// The directories inside `.git/` holding the files below: all an inotify
/// backend has to watch there (workspace-relative, trailing '/').
inline constexpr std::string_view vcs_state_dirs[] = {".git/", ".git/info/"};

/// `path` (a directory, no trailing '/') is one of `vcs_state_dirs`: when it
/// appears after startup or is replaced, its watch has to be taken again.
constexpr bool is_vcs_state_dir(std::string_view path) noexcept {
    for (const std::string_view dir : vcs_state_dirs) {
        if (dir.substr(0, dir.size() - 1) == path) {
            return true;
        }
    }
    return false;
}

/// `path` is inside the workspace root's `.git/` directory.
constexpr bool in_vcs_dir(std::string_view path) noexcept {
    return path.starts_with(".git/");
}

/// A write to `path` (workspace-relative) may have rewritten the work tree or
/// its ignore rules: rescan from the root.
constexpr bool vcs_rewrites_tree(std::string_view path) noexcept {
    return path == ".git/HEAD" || path == ".git/ORIG_HEAD" || path == ".git/info/exclude" ||
           path == ".git/config";
}

} // namespace ulsp::watch

#endif // ULSP_ENGINE_WATCH_VCS_STATE_HPP
