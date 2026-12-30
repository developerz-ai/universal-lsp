// The parallel directory walk: one task per directory on the background pool.
// POSIX: `openat` against the root fd, `d_type` so only kept regular files pay
// for a `stat`. Windows: the directory's own listing, which holds the stats.
//
// Ignored directories are never entered (git's "cannot re-include under an
// excluded directory" falls out of that), except one that holds files git tracks: those
// and nothing else are taken. Symlinks are never followed and
// never indexed — git records the link, not its target — so a symlink loop
// cannot make the walk loop. Unreadable directories are reported in
// `problems` and skipped, never fatal and never silent.
//
// `walk` BLOCKS its caller until every directory task finished, so it must
// not run on a `BackgroundPool` worker of the pool it fans out to.
#ifndef ULSP_ENGINE_WORKSPACE_WALKER_HPP
#define ULSP_ENGINE_WORKSPACE_WALKER_HPP

#include "engine/core/thread_pool.hpp"
#include "engine/workspace/config.hpp"
#include "engine/workspace/gitignore.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::workspace {

/// What `stat` says about a file — the fast path's "unchanged?" key.
struct FileStat {
    std::uint64_t size = 0;
    std::int64_t mtime_ns = 0;
    std::uint64_t inode = 0; // 0 where the platform has none cheaply (Windows)
    /// When anything about the file last changed, its mtime included: `touch -r`, `cp -p` and a
    /// rename show here and nowhere else. 0, or the mtime again, where a file system has none.
    std::int64_t change_ns = 0;

    friend bool operator==(const FileStat&, const FileStat&) = default;
};

struct WalkedFile {
    std::string path; // workspace-relative, '/'-separated
    FileStat stat;
};

struct WalkProblem {
    std::string path; // workspace-relative
    std::string reason;
};

struct WalkStart {
    /// Workspace-relative directory to walk, trailing '/' ("" for the root).
    std::string dir;
    /// The ignore layer in effect for its parent; its own `.gitignore` is read by the
    /// walk. Must outlive the walk.
    const IgnoreLayer* layer = nullptr;
    /// A directory git ignores: only what it tracks there (`Verdict::take_tracked`).
    bool tracked_only = false;
};

struct WalkSpec {
    std::filesystem::path root; // the workspace root
    /// The workspace root relative to the git root, trailing '/' ("" when equal).
    std::string root_prefix;
    /// None below another.
    std::vector<WalkStart> starts;
    const Config* config = nullptr;
    /// What git tracks. Must outlive the walk.
    const TrackedFiles* tracked = nullptr;
    /// Called with each directory (workspace-relative, trailing '/') BEFORE it
    /// is listed, on pool threads and possibly several at once. The workspace
    /// starts the directory's watch here: watch, then list, so a file created
    /// in between is either listed or reported, never neither.
    std::function<void(std::string_view dir)> before_list = {};
};

struct WalkResult {
    std::vector<WalkedFile> files; // sorted by path
    std::vector<std::string> dirs; // workspace-relative, trailing '/', the starts included; sorted
    std::vector<WalkProblem> problems;
    /// The directories of `problems` that could not be listed, or only in part: a file below one
    /// that is not in `files` may be there all the same.
    std::vector<std::string> unlisted;
    /// Every entry met whose verdict was `left_out`, workspace-relative; a directory with
    /// a trailing '/'.
    std::vector<std::string> left_out;
    /// Each walked directory (git-root-relative, trailing '/') and its layer.
    std::vector<std::pair<std::string, const IgnoreLayer*>> layers;
    /// Owners of the layers built from `.gitignore` files met on the way.
    std::vector<std::unique_ptr<IgnoreLayer>> owned_layers;
    std::size_t symlinks_skipped = 0;
};

/// Stops early (returning what it has) when `stop` fires.
WalkResult walk(const WalkSpec& spec, core::BackgroundPool& pool, std::stop_token stop = {});

} // namespace ulsp::workspace

#endif // ULSP_ENGINE_WORKSPACE_WALKER_HPP
