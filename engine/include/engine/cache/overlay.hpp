// A stacked index (Glean-style): an immutable base checkpoint — another checkout's
// cache for a worktree, a snapshot for review-at-sha — under a workspace that starts
// from it. The base is read-only: its facts answer
// lookups for unchanged content, its file table and records seed the first
// sync, and the workspace's own checkpoints store only the delta.
#ifndef ULSP_ENGINE_CACHE_OVERLAY_HPP
#define ULSP_ENGINE_CACHE_OVERLAY_HPP

#include "engine/cache/checkpoint.hpp"
#include "engine/cache/location.hpp"

#include <filesystem>
#include <memory>
#include <optional>

namespace ulsp::cache {

class OverlayBase {
public:
    /// Loads `dir`'s checkpoint and, transitively, the base it names (a
    /// worktree cache over a main checkout cache), at most `max_depth` deep.
    /// Throws CacheRejected when any of them is unusable. `health` (may be null)
    /// hears of an entry of any of them that does not decode later.
    static std::unique_ptr<OverlayBase>
    open(const std::filesystem::path& dir,
         const std::shared_ptr<indexer::DecodeHealth>& health = {});

    static constexpr int max_depth = 4;

    /// Thread-safe: reads immutable maps only.
    indexer::FactsLookup lookup() const;

    const std::filesystem::path& dir() const noexcept { return dir_; }

    const LoadedCheckpoint& checkpoint() const noexcept { return checkpoint_; }

private:
    OverlayBase(std::filesystem::path dir, std::unique_ptr<OverlayBase> below);

    std::shared_ptr<const indexer::Extracted> find(const analysis::extract::FactsKey& key) const;

    static std::unique_ptr<OverlayBase>
    open_at(const std::filesystem::path& dir, int depth,
            const std::shared_ptr<indexer::DecodeHealth>& health);

    std::filesystem::path dir_;
    std::unique_ptr<OverlayBase> below_;
    LoadedCheckpoint checkpoint_;
};

/// The base a workspace without an index of its own starts from: the cache directory of
/// the nearest checkout of the same repository that has a complete index of the same
/// directory. Nearest: at the same commit, then the main checkout, then the index
/// written last, then by path. nullopt when there is none.
///
/// A linked worktree's index that itself lies over a base is not one: every worktree
/// stands on the same index, not on each other in a chain, and two can never stand on
/// one another.
std::optional<std::filesystem::path> default_base_dir(const std::filesystem::path& root,
                                                      const CacheEnv& env);

/// What an update leaves: the index that another version of ulsp keeps of the tree now at
/// `root`, the last used one, when this version has none and no checkout's to start from.
/// Whoever owns the repository had it indexed, so this version may do it unasked. nullopt
/// for a directory that is no project (no_project_in): 1.2.0 indexed a home directory.
std::optional<std::filesystem::path> index_before_update(const std::filesystem::path& root,
                                                         const CacheEnv& env);

} // namespace ulsp::cache

#endif // ULSP_ENGINE_CACHE_OVERLAY_HPP
