// The definitions of a script that are one more of something another place declares: `this.open =
// () => 1` gives an object another `open` than its class has, and `interface Till` in a `declare
// module './till'` adds to the one of that module. Each has a whole name of its own, and is not
// renamed without the other.
#ifndef ULSP_ENGINE_SRC_INDEX_ADDED_DEFINITIONS_HPP
#define ULSP_ENGINE_SRC_INDEX_ADDED_DEFINITIONS_HPP

#include "analysis/extract/file_facts.hpp"
#include "engine/index/index_snapshot.hpp"

#include <cstdint>
#include <filesystem>

namespace ulsp::indexer {

/// Definition `def` of `file`, whose facts those are.
struct DefinitionOf {
    std::uint32_t file = 0;
    const analysis::extract::FileFacts* facts = nullptr;
    std::uint32_t def = 0;
};

/// Whether definition `def` is written as one that adds to another.
bool adds_to_another(const analysis::extract::FileFacts& facts, std::uint32_t def);

/// Whether `added` may be one more of `to`, which has its name. `root`: the workspace's.
bool adds_to(const IndexSnapshot& snap, const std::filesystem::path& root,
             const DefinitionOf& added, const DefinitionOf& to);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_ADDED_DEFINITIONS_HPP
