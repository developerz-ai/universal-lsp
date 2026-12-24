// Which workspace a directory belongs to when nobody named one: a command without
// `--root`, a client that starts `ulsp serve` somewhere inside a repository. Without
// this a subdirectory would get an index of its own, blind to every use outside it.
#ifndef ULSP_ENGINE_CACHE_WORKSPACE_ROOT_HPP
#define ULSP_ENGINE_CACHE_WORKSPACE_ROOT_HPP

#include "engine/core/private_dir.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

namespace ulsp::cache {

struct WorkspaceRoot {
    /// What makes `root` the one.
    enum class By : std::uint8_t {
        itself,     // it is the directory asked about
        index,      // the nearest directory above it with an index marker (marker.hpp)
        repository, // no index: the top of the git repository
    };

    std::filesystem::path root;
    By by = By::itself;

    /// "the workspace is /repo, the top of this repository"; "" for the directory itself.
    std::string note() const;
};

/// The workspace `dir` belongs to: the nearest directory, `dir` first, with an index
/// marker; else the top of its git repository; else `dir`. Never past that top, whose
/// `.git` is a directory or, in a worktree or a submodule, a file. Nor into a directory
/// that is not `owned`: what lies there configures ulsp, and another user wrote it.
WorkspaceRoot workspace_root_of(
    const std::filesystem::path& dir,
    const std::function<bool(const std::filesystem::path&)>& owned = core::owned_by_user);

} // namespace ulsp::cache

#endif // ULSP_ENGINE_CACHE_WORKSPACE_ROOT_HPP
