// The blocks that add to a type, `impl Till {}` or `extension Till {}`, to who asks what uses it.
// Their heads are references of the type, listed and renamed as all are, and where the graph has an
// edge for nothing else it says "uses" of what is a part of the type.
#ifndef ULSP_ENGINE_SRC_INDEX_OWN_BLOCKS_HPP
#define ULSP_ENGINE_SRC_INDEX_OWN_BLOCKS_HPP

#include "engine/index/index_snapshot.hpp"
#include "index/file_refs.hpp"

#include <cstdint>
#include <map>
#include <set>

namespace ulsp::indexer {

class OwnBlocks {
public:
    /// `snap` must outlive it.
    explicit OwnBlocks(const IndexSnapshot& snap) : snap_(snap), read_(snap) {}

    /// Whether `use`, an edge to `node`, stands for the heads of the type's own blocks alone.
    bool only(std::uint32_t node, const QueryEdge& use);

    /// The same of blocks in the file of the type. One in another file is no use of it either, but
    /// that file changes with the type.
    bool only_beside(std::uint32_t node, const QueryEdge& use);

private:
    /// Whether a block's head stands in definition `scope` of the file, of whatever type.
    bool has_heads(std::uint32_t file, std::uint32_t scope);

    const IndexSnapshot& snap_;
    FileRefs read_;
    std::map<std::uint32_t, std::set<std::uint32_t>> heads_; // by file, the scopes that have one
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_OWN_BLOCKS_HPP
