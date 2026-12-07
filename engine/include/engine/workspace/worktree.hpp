// Where git keeps state for a work tree, read from disk — no `git` process.
//
//   plain checkout   <root>/.git/            git_dir == common_dir == <root>/.git
//   linked worktree  <root>/.git is a file   "gitdir: <main>/.git/worktrees/<name>",
//                                            whose `commondir` names <main>/.git
//   submodule        <root>/.git is a file   "gitdir: <super>/.git/modules/<name>", no commondir
//
// A linked worktree's `base_checkout` is the main work tree. The engine cache
// (ADR 0014, slice 12) layers a worktree's delta over the base checkout's
// index read-only, so a fresh worktree is not a cold index.
#ifndef ULSP_ENGINE_WORKSPACE_WORKTREE_HPP
#define ULSP_ENGINE_WORKSPACE_WORKTREE_HPP

#include <filesystem>
#include <optional>

namespace ulsp::workspace {

struct GitLayout {
    std::filesystem::path work_root;  // the directory holding `.git`
    std::filesystem::path git_dir;    // HEAD, index; per-worktree state
    std::filesystem::path common_dir; // config, info/exclude, objects
    /// The main work tree of a linked worktree; nullopt otherwise (plain
    /// checkout, submodule, or a bare main repository).
    std::optional<std::filesystem::path> base_checkout;

    bool is_linked_worktree() const noexcept { return base_checkout.has_value(); }
};

/// Walks up from `start` (a directory) to the nearest `.git`. nullopt when
/// there is none. A `.git` file that does not say `gitdir: <path>`, or names a
/// missing directory, is a `ConfigError` naming the file and the fix: a broken
/// layout fails loudly rather than silently indexing without ignore rules.
std::optional<GitLayout> find_git_layout(const std::filesystem::path& start);

} // namespace ulsp::workspace

#endif // ULSP_ENGINE_WORKSPACE_WORKTREE_HPP
