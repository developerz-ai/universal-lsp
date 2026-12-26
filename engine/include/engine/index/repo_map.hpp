// Whole-repo views for `map` (slice 13): personalised PageRank over the
// dependency graph (aider's repo map, focused on what the agent is looking
// at), and file communities for the architecture view. New beside
// queries.hpp; pure over one snapshot.
#ifndef ULSP_ENGINE_INDEX_REPO_MAP_HPP
#define ULSP_ENGINE_INDEX_REPO_MAP_HPP

#include "engine/index/queries.hpp"

#include <cstdint>
#include <vector>

namespace ulsp::indexer {

/// Rank per dense node. Rank flows from a referencer to what it references
/// (calls, imports, extends ...), so heavily used symbols rank high; with
/// `focus` the walk restarts on those nodes only, ranking their
/// neighbourhood. Empty focus: uniform restart.
std::vector<double> personalized_pagerank(const IndexSnapshot& snap,
                                          const std::vector<std::uint32_t>& focus,
                                          int iterations = 20);

struct Community {
    std::vector<std::uint32_t> files; // indices into snap.files(), sorted by path
    std::size_t internal_edges = 0;
    std::size_t external_edges = 0;
};

/// Files grouped by label propagation over certain file-to-file dependency edges
/// (a guess ties no two files); deterministic (ties break on the smaller label).
/// Largest first.
std::vector<Community> file_communities(const IndexSnapshot& snap);

/// Certain incoming dependency edges per dense node.
std::vector<std::uint32_t> fan_in(const IndexSnapshot& snap);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_REPO_MAP_HPP
