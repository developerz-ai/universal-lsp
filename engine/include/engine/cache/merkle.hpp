// A directory Merkle tree over file content hashes (Cursor's idea): a
// directory's hash is the hash of its children's names and hashes, so two
// trees with equal root hashes hold identical content, and `diff` descends
// only into directories whose hashes differ. What a worktree overlay or a
// review-at-sha snapshot uses to say "these N files differ from the base"
// without comparing every row.
#ifndef ULSP_ENGINE_CACHE_MERKLE_HPP
#define ULSP_ENGINE_CACHE_MERKLE_HPP

#include "engine/core/hash.hpp"

#include <span>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::cache {

struct MerkleLeaf {
    std::string path; // workspace-relative file path
    core::Hash128 hash;
};

class MerkleTree {
public:
    /// Entries for every directory ("" is the root, others end in '/') and
    /// every file, sorted by path.
    struct Entry {
        std::string path;
        core::Hash128 hash;
    };

    MerkleTree() = default;

    /// `leaves` in any order; a duplicate path is an InvariantError.
    static MerkleTree build(const std::vector<MerkleLeaf>& leaves);

    /// Restores a persisted tree; `entries` must be what entries() returned.
    static MerkleTree from_entries(std::vector<Entry> entries);

    core::Hash128 root() const noexcept;

    std::span<const Entry> entries() const noexcept { return entries_; }

    /// Files added, removed or changed between `a` and `b`, sorted, visiting
    /// only subtrees whose hashes differ. Also returns how many directories
    /// were descended into (the "walked only what differs" counter).
    static std::pair<std::vector<std::string>, std::size_t> diff(const MerkleTree& a,
                                                                 const MerkleTree& b);

private:
    const Entry* find(std::string_view path) const;
    /// Direct children of directory `dir` (paths), sorted.
    std::vector<std::string_view> children(std::string_view dir) const;

    std::vector<Entry> entries_;
};

} // namespace ulsp::cache

#endif // ULSP_ENGINE_CACHE_MERKLE_HPP
