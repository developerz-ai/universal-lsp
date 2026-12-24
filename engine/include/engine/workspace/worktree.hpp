// Where git keeps state for a work tree, read from disk — no `git` process.
//
//   plain checkout   <root>/.git/            git_dir == common_dir == <root>/.git
//   linked worktree  <root>/.git is a file   "gitdir: <main>/.git/worktrees/<name>",
//                                            whose `commondir` names <main>/.git
//   submodule        <root>/.git is a file   "gitdir: <super>/.git/modules/<name>", no commondir
//
// Every checkout of one repository shares its `common_dir`, and most of its files. The
// engine cache (ADR 0014) starts a checkout it has no index of from another one's
// (cache/overlay.hpp), so a fresh worktree is not a cold index. A bare repository has no
// main work tree: its worktrees have each other.
#ifndef ULSP_ENGINE_WORKSPACE_WORKTREE_HPP
#define ULSP_ENGINE_WORKSPACE_WORKTREE_HPP

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace ulsp::workspace {

struct GitLayout {
    std::filesystem::path work_root;  // the directory holding `.git`
    std::filesystem::path git_dir;    // HEAD, index; per-worktree state
    std::filesystem::path common_dir; // config, info/exclude, objects

    /// `common_dir` is another directory: this is one of the repository's worktrees.
    bool is_linked_worktree() const { return git_dir != common_dir; }
};

/// Another work tree of the same repository.
struct Checkout {
    std::filesystem::path root;
    /// The commit its HEAD names, in hex; "" when that cannot be told without git
    /// (an unborn branch, a reftable).
    std::string commit;
    bool main = false; // the one that holds `.git/`; never in a bare repository
};

/// The checkouts of `layout`'s repository that are on disk, but the one it is of: the
/// main one, then the linked ones by name. One git still lists after its directory was
/// deleted, moved or taken by something else is not one of them.
std::vector<Checkout> other_checkouts(const GitLayout& layout);

/// The commit `git_dir`'s HEAD names, as `Checkout::commit`.
std::string head_commit(const std::filesystem::path& git_dir,
                        const std::filesystem::path& common_dir);

/// Walks up from `start` (a directory) to the nearest `.git`. nullopt when
/// there is none. A `.git` file that does not say `gitdir: <path>`, or names a
/// missing directory, is a `ConfigError` naming the file and the fix: a broken
/// layout fails loudly rather than silently indexing without ignore rules.
std::optional<GitLayout> find_git_layout(const std::filesystem::path& start);

} // namespace ulsp::workspace

#endif // ULSP_ENGINE_WORKSPACE_WORKTREE_HPP
